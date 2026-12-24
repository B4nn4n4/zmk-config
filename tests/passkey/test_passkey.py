"""Host unit tests for src/passkey_cbor.c and src/passkey_ctap2.c."""

import asyncio
import contextlib
import ctypes
import io
import runpy
from types import SimpleNamespace
from unittest.mock import patch
import hashlib
import hmac
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes


ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "src"

# Minimal NIST P-256 arithmetic for self-contained ECDSA & ECDH tests.
P256_P = 0xFFFFFFFF00000001000000000000000000000000FFFFFFFFFFFFFFFFFFFFFFFF
P256_A = P256_P - 3
P256_N = 0xFFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551
P256_G = (
    0x6B17D1F2E12C4247F8BCE6E563A440F277037D812DEB33A0F4A13945D898C296,
    0x4FE342E2FE1A7F9B8EE7EB4A7C0F9E162BCE33576B315ECECBB6406837BF51F5,
)


def p256_add(p1, p2):
    if p1 is None:
        return p2
    if p2 is None:
        return p1
    x1, y1 = p1
    x2, y2 = p2
    if x1 == x2:
        if (y1 + y2) % P256_P == 0:
            return None
        lam = (3 * x1 * x1 + P256_A) * pow(2 * y1, -1, P256_P) % P256_P
    else:
        lam = (y2 - y1) * pow(x2 - x1, -1, P256_P) % P256_P
    x3 = (lam * lam - x1 - x2) % P256_P
    y3 = (lam * (x1 - x3) - y1) % P256_P
    return (x3, y3)


def p256_mul(k, point=P256_G):
    res = None
    addend = point
    while k:
        if k & 1:
            res = p256_add(res, addend)
        addend = p256_add(addend, addend)
        k >>= 1
    return res


def p256_sign_hash(priv_bytes, hash_bytes):
    d = int.from_bytes(priv_bytes, "big")
    z = int.from_bytes(hash_bytes, "big")
    k = (int.from_bytes(hashlib.sha256(priv_bytes + hash_bytes).digest(), "big") % (P256_N - 1)) + 1
    x, _ = p256_mul(k)
    r = x % P256_N
    s = (pow(k, -1, P256_N) * (z + r * d)) % P256_N
    return r.to_bytes(32, "big") + s.to_bytes(32, "big")


def parse_der_sig(der):
    if len(der) < 8 or der[0] != 0x30 or der[1] != len(der) - 2:
        raise ValueError("Invalid DER sequence")
    pos = 2
    vals = []
    for _ in range(2):
        if der[pos] != 0x02:
            raise ValueError("Expected DER integer")
        n = der[pos + 1]
        raw = der[pos + 2 : pos + 2 + n]
        vals.append(int.from_bytes(raw, "big"))
        pos += 2 + n
    if pos != len(der):
        raise ValueError("Trailing DER bytes")
    return vals[0], vals[1]


def p256_verify_der(pub_x, pub_y, hash_bytes, der_sig):
    r, s = parse_der_sig(der_sig)
    if not (1 <= r < P256_N and 1 <= s < P256_N):
        return False
    z = int.from_bytes(hash_bytes, "big")
    w = pow(s, -1, P256_N)
    u1 = (z * w) % P256_N
    u2 = (r * w) % P256_N
    q = (int.from_bytes(pub_x, "big"), int.from_bytes(pub_y, "big"))
    pt = p256_add(p256_mul(u1), p256_mul(u2, q))
    return pt is not None and (pt[0] % P256_N) == r


# Exercise the same AES-256-CBC primitive as the BLE client. This replaces the
# self-contained 16-byte block CBC cipher (Feistel + SHA-256) for host tests.
def cbc(key, data, encrypt):
    cipher = Cipher(algorithms.AES(key), modes.CBC(bytes(16)))
    op = cipher.encryptor() if encrypt else cipher.decryptor()
    return op.update(data) + op.finalize()


def aes_encrypt(key, data):
    return cbc(key, data, True)


def aes_decrypt(key, data):
    return cbc(key, data, False)


def cbor_encode(obj):
    def head(major, n):
        p = major << 5
        if n < 24:
            return bytes([p | n])
        if n <= 0xFF:
            return bytes([p | 24, n])
        if n <= 0xFFFF:
            return bytes([p | 25]) + struct.pack(">H", n)
        return bytes([p | 26]) + struct.pack(">I", n)

    if isinstance(obj, bool):
        return bytes([0xF5 if obj else 0xF4])
    if isinstance(obj, int):
        return head(0, obj) if obj >= 0 else head(1, -1 - obj)
    if isinstance(obj, bytes):
        return head(2, len(obj)) + obj
    if isinstance(obj, str):
        b = obj.encode("utf-8")
        return head(3, len(b)) + b
    if isinstance(obj, list):
        return head(4, len(obj)) + b"".join(cbor_encode(x) for x in obj)
    if isinstance(obj, dict):
        return head(5, len(obj)) + b"".join(cbor_encode(k) + cbor_encode(v) for k, v in obj.items())
    raise TypeError(type(obj))


def cbor_decode(data, pos=0):
    ib = data[pos]
    pos += 1
    major = ib >> 5
    ai = ib & 0x1F
    if ai < 24:
        val = ai
    elif ai == 24:
        val = data[pos]
        pos += 1
    elif ai == 25:
        val = struct.unpack(">H", data[pos : pos + 2])[0]
        pos += 2
    elif ai == 26:
        val = struct.unpack(">I", data[pos : pos + 4])[0]
        pos += 4
    else:
        raise ValueError(f"Unsupported CBOR ai={ai}")

    if major == 0:
        return val, pos
    if major == 1:
        return -1 - val, pos
    if major == 2:
        return data[pos : pos + val], pos + val
    if major == 3:
        return data[pos : pos + val].decode("utf-8"), pos + val
    if major == 4:
        arr = []
        for _ in range(val):
            item, pos = cbor_decode(data, pos)
            arr.append(item)
        return arr, pos
    if major == 5:
        mp = {}
        for _ in range(val):
            k, pos = cbor_decode(data, pos)
            v, pos = cbor_decode(data, pos)
            mp[k] = v
        return mp, pos
    if major == 7:
        if val == 20:
            return False, pos
        if val == 21:
            return True, pos
    raise ValueError(f"Unsupported CBOR major={major} val={val}")


class PasskeyPinState(ctypes.Structure):
    _fields_ = [
        ("pin_set", ctypes.c_uint8),
        ("retries", ctypes.c_uint8),
        ("reserved", ctypes.c_uint8 * 2),
        ("pin_hash", ctypes.c_uint8 * 16),
    ]


class PasskeyRkEntry(ctypes.Structure):
    _fields_ = [
        ("valid", ctypes.c_uint8),
        ("user_id_len", ctypes.c_uint8),
        ("user_name_len", ctypes.c_uint8),
        ("reserved", ctypes.c_uint8),
        ("rp_id_hash", ctypes.c_uint8 * 32),
        ("nonce", ctypes.c_uint8 * 32),
        ("user_id", ctypes.c_uint8 * 64),
        ("user_name", ctypes.c_char * 32),
    ]


RANDOM_CB = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t)
SHA256_CB = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t, ctypes.POINTER(ctypes.c_uint8))
PUBKEY_CB = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.POINTER(ctypes.c_uint8), ctypes.POINTER(ctypes.c_uint8))
SIGN_CB = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.POINTER(ctypes.c_uint8), ctypes.POINTER(ctypes.c_uint8))
ECDH_CB = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.POINTER(ctypes.c_uint8), ctypes.POINTER(ctypes.c_uint8), ctypes.POINTER(ctypes.c_uint8))
AES_CB = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.POINTER(ctypes.c_uint8), ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t)
UP_CB = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_bool)
COUNT_CB = ctypes.CFUNCTYPE(ctypes.c_uint32, ctypes.c_void_p)
UPTIME_CB = ctypes.CFUNCTYPE(ctypes.c_int64, ctypes.c_void_p)
SAVE_PIN_CB = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.POINTER(PasskeyPinState))
SAVE_RK_CB = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_uint8, ctypes.POINTER(PasskeyRkEntry))
RESET_CB = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8))


class PasskeyOps(ctypes.Structure):
    _fields_ = [
        ("ctx", ctypes.c_void_p),
        ("random_bytes", RANDOM_CB),
        ("sha256", SHA256_CB),
        ("p256_public_key", PUBKEY_CB),
        ("p256_sign_hash", SIGN_CB),
        ("p256_ecdh", ECDH_CB),
        ("aes256_cbc_encrypt", AES_CB),
        ("aes256_cbc_decrypt", AES_CB),
        ("wait_user_presence", UP_CB),
        ("next_sign_count", COUNT_CB),
        ("uptime_ms", UPTIME_CB),
        ("save_pin_state", SAVE_PIN_CB),
        ("save_rk_entry", SAVE_RK_CB),
        ("reset_storage", RESET_CB),
    ]


class PasskeyNextAssertion(ctypes.Structure):
    _fields_ = [
        ("count", ctypes.c_uint8),
        ("index", ctypes.c_uint8),
        ("flags", ctypes.c_uint8),
        ("include_user_name", ctypes.c_bool),
        ("rp_id_hash", ctypes.c_uint8 * 32),
        ("client_data_hash", ctypes.c_uint8 * 32),
        ("slots", ctypes.c_uint8 * 32),
        ("last_ms", ctypes.c_int64),
    ]


class PasskeyAuthenticator(ctypes.Structure):
    _fields_ = [
        ("master_key", ctypes.c_uint8 * 32),
        ("aaguid", ctypes.c_uint8 * 16),
        ("master_key_ready", ctypes.c_bool),
        ("pin", PasskeyPinState),
        ("pin_boot_failures", ctypes.c_uint8),
        ("pin_token_ready", ctypes.c_bool),
        ("pin_token", ctypes.c_uint8 * 32),
        ("ecdh_ready", ctypes.c_bool),
        ("ecdh_priv", ctypes.c_uint8 * 32),
        ("ecdh_pub_x", ctypes.c_uint8 * 32),
        ("ecdh_pub_y", ctypes.c_uint8 * 32),
        ("rk", PasskeyRkEntry * 32),
        ("next_assert", PasskeyNextAssertion),
        ("ops", PasskeyOps),
    ]


class FidoBleRx(ctypes.Structure):
    _fields_ = [
        ("active", ctypes.c_bool),
        ("cmd", ctypes.c_uint8),
        ("expected_seq", ctypes.c_uint8),
        ("total_len", ctypes.c_uint16),
        ("received", ctypes.c_uint16),
        ("error_code", ctypes.c_uint8),
        ("buf", ctypes.c_uint8 * 1024),
    ]


class FidoBleTx(ctypes.Structure):
    _fields_ = [
        ("cmd", ctypes.c_uint8),
        ("payload", ctypes.POINTER(ctypes.c_uint8)),
        ("len", ctypes.c_size_t),
        ("offset", ctypes.c_size_t),
        ("seq", ctypes.c_uint8),
        ("started", ctypes.c_bool),
    ]


class PasskeyCoreTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmpdir = tempfile.TemporaryDirectory()
        cls.so_path = Path(cls.tmpdir.name) / "libpasskey.so"
        subprocess.run(
            [
                "gcc",
                "-shared",
                "-fPIC",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-std=c11",
                str(SRC / "passkey_cbor.c"),
                str(SRC / "passkey_ctap2.c"),
                "-o",
                str(cls.so_path),
            ],
            check=True,
        )
        cls.lib = ctypes.CDLL(str(cls.so_path))
        cls.lib.passkey_ctap2_handle.argtypes = [
            ctypes.POINTER(PasskeyAuthenticator),
            ctypes.c_char_p,
            ctypes.c_size_t,
            ctypes.c_char_p,
            ctypes.c_size_t,
        ]
        cls.lib.passkey_ctap2_handle.restype = ctypes.c_size_t
        cls.lib.fido_ble_rx_reset.argtypes = [ctypes.POINTER(FidoBleRx)]
        cls.lib.fido_ble_rx_feed.argtypes = [ctypes.POINTER(FidoBleRx), ctypes.c_char_p, ctypes.c_size_t]
        cls.lib.fido_ble_rx_feed.restype = ctypes.c_int
        cls.lib.fido_ble_tx_init.argtypes = [
            ctypes.POINTER(FidoBleTx),
            ctypes.c_uint8,
            ctypes.POINTER(ctypes.c_uint8),
            ctypes.c_size_t,
        ]
        cls.lib.fido_ble_tx_next.argtypes = [ctypes.POINTER(FidoBleTx), ctypes.c_char_p, ctypes.c_size_t]
        cls.lib.fido_ble_tx_next.restype = ctypes.c_size_t

    @classmethod
    def tearDownClass(cls):
        cls.tmpdir.cleanup()

    def setUp(self):
        self.rand_seed = 0
        self.sign_count = 0
        self.up_result = 0
        self.fail_sign = False
        self.fail_reset = False
        self.up_calls = 0
        self.uptime = 5000
        self.saved_pins = 0
        self.saved_rks = {}
        self.resets = 0

        def random_cb(_ctx, out, length):
            self.rand_seed += 1
            data = hashlib.sha256(f"rng-{self.rand_seed}".encode()).digest()
            for i in range(length):
                out[i] = data[i % len(data)]
            return True

        def sha256_cb(_ctx, data, length, out):
            digest = hashlib.sha256(ctypes.string_at(data, length)).digest()
            ctypes.memmove(out, digest, 32)
            return True

        def pubkey_cb(_ctx, priv, pub_x, pub_y):
            d = int.from_bytes(ctypes.string_at(priv, 32), "big")
            x, y = p256_mul(d)
            ctypes.memmove(pub_x, x.to_bytes(32, "big"), 32)
            ctypes.memmove(pub_y, y.to_bytes(32, "big"), 32)
            return True

        def sign_cb(_ctx, priv, h, out):
            if self.fail_sign:
                return False
            sig = p256_sign_hash(ctypes.string_at(priv, 32), ctypes.string_at(h, 32))
            ctypes.memmove(out, sig, 64)
            return True

        def ecdh_cb(_ctx, priv, px, py, shared_x):
            d = int.from_bytes(ctypes.string_at(priv, 32), "big")
            pt = (int.from_bytes(ctypes.string_at(px, 32), "big"), int.from_bytes(ctypes.string_at(py, 32), "big"))
            sx, _ = p256_mul(d, pt)
            ctypes.memmove(shared_x, sx.to_bytes(32, "big"), 32)
            return True

        def aes_enc_cb(_ctx, key, inp, out, length):
            res = aes_encrypt(ctypes.string_at(key, 32), ctypes.string_at(inp, length))
            ctypes.memmove(out, res, length)
            return True

        def aes_dec_cb(_ctx, key, inp, out, length):
            res = aes_decrypt(ctypes.string_at(key, 32), ctypes.string_at(inp, length))
            ctypes.memmove(out, res, length)
            return True

        def up_cb(_ctx, reset):
            self.reset_prompt = reset
            self.up_calls += 1
            return self.up_result

        def count_cb(_ctx):
            self.sign_count += 1
            return self.sign_count

        def uptime_cb(_ctx):
            return self.uptime

        def save_pin_cb(_ctx, _state):
            self.saved_pins += 1
            return True

        def save_rk_cb(_ctx, slot, _entry):
            self.saved_rks[slot] = True
            return True

        def reset_cb(_ctx, _new_master):
            if self.fail_reset:
                return False
            self.resets += 1
            self.sign_count = 0
            self.saved_rks.clear()
            return True

        self._cbs = (
            RANDOM_CB(random_cb),
            SHA256_CB(sha256_cb),
            PUBKEY_CB(pubkey_cb),
            SIGN_CB(sign_cb),
            ECDH_CB(ecdh_cb),
            AES_CB(aes_enc_cb),
            AES_CB(aes_dec_cb),
            UP_CB(up_cb),
            COUNT_CB(count_cb),
            UPTIME_CB(uptime_cb),
            SAVE_PIN_CB(save_pin_cb),
            SAVE_RK_CB(save_rk_cb),
            RESET_CB(reset_cb),
        )
        self.auth = PasskeyAuthenticator()
        master = hashlib.sha256(b"hatsu-test-master-key").digest()
        aaguid = b"HATSU-PASSKEY01\x00"
        ctypes.memmove(self.auth.master_key, master, 32)
        ctypes.memmove(self.auth.aaguid, aaguid, 16)
        self.auth.master_key_ready = True
        self.auth.pin.retries = 8
        self.auth.ops = PasskeyOps(None, *self._cbs)

    def send_ctap(self, cmd, payload=b""):
        req = bytes([cmd]) + payload
        out = ctypes.create_string_buffer(1024)
        n = self.lib.passkey_ctap2_handle(ctypes.byref(self.auth), req, len(req), out, len(out))
        self.assertGreaterEqual(n, 1)
        return out.raw[0], out.raw[1:n]

    def client_ecdh(self):
        status, body = self.send_ctap(0x06, cbor_encode({1: 1, 2: 2}))
        self.assertEqual(status, 0x00)
        resp, _ = cbor_decode(body)
        dev_key = resp[1]
        self.assertEqual(dev_key[1], 2)
        self.assertEqual(dev_key[3], -25)
        self.assertEqual(dev_key[-1], 1)

        cli_priv = 0x123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF
        cx, cy = p256_mul(cli_priv)
        cli_cose = {1: 2, 3: -25, -1: 1, -2: cx.to_bytes(32, "big"), -3: cy.to_bytes(32, "big")}
        dev_pt = (int.from_bytes(dev_key[-2], "big"), int.from_bytes(dev_key[-3], "big"))
        sx, _ = p256_mul(cli_priv, dev_pt)
        shared_secret = hashlib.sha256(sx.to_bytes(32, "big")).digest()
        return cli_cose, shared_secret

    def test_get_info(self):
        status, body = self.send_ctap(0x04)
        self.assertEqual(status, 0x00)
        info, end = cbor_decode(body)
        self.assertEqual(end, len(body))
        self.assertEqual(info[1], ["FIDO_2_0"])
        self.assertEqual(info[3], b"HATSU-PASSKEY01\x00")
        self.assertEqual(info[4], {"rk": True, "up": True, "clientPin": False})
        self.assertEqual(info[5], 1024)
        self.assertEqual(info[6], [1])

    def test_initial_retries_and_short_pin(self):
        # 1. Initial retries = 8
        status, body = self.send_ctap(0x06, cbor_encode({1: 1, 2: 1}))
        self.assertEqual(status, 0x00)
        self.assertEqual(cbor_decode(body)[0][3], 8)

        # 2. Reject short PIN (< 4 bytes)
        cli_cose, secret = self.client_ecdh()
        bad_pin = b"123".ljust(64, b"\x00")
        bad_enc = aes_encrypt(secret, bad_pin)
        bad_auth = hmac.new(secret, bad_enc, hashlib.sha256).digest()[:16]
        status, _ = self.send_ctap(0x06, cbor_encode({1: 1, 2: 3, 3: cli_cose, 4: bad_auth, 5: bad_enc}))
        self.assertEqual(status, 0x37)

    def set_pin(self):
        cli_cose, secret = self.client_ecdh()
        # 3. Set PIN = "1234"
        pin1 = b"1234".ljust(64, b"\x00")
        pin1_enc = aes_encrypt(secret, pin1)
        pin1_auth = hmac.new(secret, pin1_enc, hashlib.sha256).digest()[:16]
        status, _ = self.send_ctap(0x06, cbor_encode({1: 1, 2: 3, 3: cli_cose, 4: pin1_auth, 5: pin1_enc}))
        self.assertEqual(status, 0x00)

        return cli_cose, secret

    def test_registration_requires_configured_pin(self):
        self.set_pin()
        # GetInfo now reports clientPin = True
        status, body = self.send_ctap(0x04)
        self.assertTrue(cbor_decode(body)[0][4]["clientPin"])

        # MakeCredential without pinAuth now fails with PIN_REQUIRED (0x36)
        cdh1 = hashlib.sha256(b"reg-alice").digest()
        base_mc = {
            1: cdh1,
            2: {"id": "example.com", "name": "Example"},
            3: {"id": b"uid-alice", "name": "alice"},
            4: [{"type": "public-key", "alg": -7}],
            7: {"rk": True},
        }
        status, _ = self.send_ctap(0x01, cbor_encode(base_mc))
        self.assertEqual(status, 0x36)

    def test_wrong_pin_and_retry_recovery(self):
        cli_cose, secret = self.set_pin()
        # 4. Wrong PIN decrements retries
        wrong_hash_enc = aes_encrypt(secret, hashlib.sha256(b"9999").digest()[:16])
        status, _ = self.send_ctap(0x06, cbor_encode({1: 1, 2: 5, 3: cli_cose, 6: wrong_hash_enc}))
        self.assertEqual(status, 0x31)
        status, body = self.send_ctap(0x06, cbor_encode({1: 1, 2: 1}))
        self.assertEqual(cbor_decode(body)[0][3], 7)

        self.get_token()
        status, body = self.send_ctap(0x06, cbor_encode({1: 1, 2: 1}))
        self.assertEqual(cbor_decode(body)[0][3], 8)

    def get_token(self):
        # 5. Re-run key agreement (rotated after bad PIN) and getPINToken with "1234"
        cli_cose, secret = self.client_ecdh()
        ok_hash_enc = aes_encrypt(secret, hashlib.sha256(b"1234").digest()[:16])
        status, body = self.send_ctap(0x06, cbor_encode({1: 1, 2: 5, 3: cli_cose, 6: ok_hash_enc}))
        self.assertEqual(status, 0x00)
        pin_token = aes_decrypt(secret, cbor_decode(body)[0][2])
        self.assertEqual(len(pin_token), 32)
        return pin_token

    def test_two_accounts_and_signatures(self):
        self.set_pin()
        pin_token = self.get_token()
        # 6. Register two discoverable credentials (alice and bob) with UV
        pubkeys = {}
        for uid, uname in ((b"uid-alice", "alice"), (b"uid-bob", "bob")):
            cdh = hashlib.sha256(b"reg-" + uid).digest()
            pauth = hmac.new(pin_token, cdh, hashlib.sha256).digest()[:16]
            req = cbor_encode(
                {
                    1: cdh,
                    2: {"id": "example.com"},
                    3: {"id": uid, "name": uname},
                    4: [{"type": "public-key", "alg": -7}],
                    7: {"rk": True},
                    8: pauth,
                    9: 1,
                }
            )
            status, body = self.send_ctap(0x01, req)
            self.assertEqual(status, 0x00)
            mc = cbor_decode(body)[0]
            ad = mc[2]
            self.assertEqual(ad[32], 0x45)  # UP | UV | AT
            cose_key, _ = cbor_decode(ad, 55 + 64)
            pubkeys[uid] = (cose_key[-2], cose_key[-3])

        # 7. GetAssertion WITHOUT allowList returns alice + numberOfCredentials=2
        cdh_ga = hashlib.sha256(b"assert-rk").digest()
        pauth_ga = hmac.new(pin_token, cdh_ga, hashlib.sha256).digest()[:16]
        status, body = self.send_ctap(
            0x02, cbor_encode({1: "example.com", 2: cdh_ga, 6: pauth_ga, 7: 1})
        )
        self.assertEqual(status, 0x00)
        ga1 = cbor_decode(body)[0]
        self.assertEqual(ga1[4], {"id": b"uid-alice", "name": "alice"})
        self.assertEqual(ga1[5], 2)
        self.assertEqual(ga1[2][32], 0x05)  # UP | UV
        self.assertTrue(
            p256_verify_der(*pubkeys[b"uid-alice"], hashlib.sha256(ga1[2] + cdh_ga).digest(), ga1[3])
        )

        # 8. GetNextAssertion returns bob without re-prompting UP
        up_before = self.up_calls
        status, body = self.send_ctap(0x08)
        self.assertEqual(status, 0x00)
        self.assertEqual(self.up_calls, up_before)
        ga2 = cbor_decode(body)[0]
        self.assertEqual(ga2[4], {"id": b"uid-bob", "name": "bob"})
        self.assertTrue(
            p256_verify_der(*pubkeys[b"uid-bob"], hashlib.sha256(ga2[2] + cdh_ga).digest(), ga2[3])
        )

        # Next call after exhaustion -> NOT_ALLOWED (0x30)
        status, _ = self.send_ctap(0x08)
        self.assertEqual(status, 0x30)

    def test_change_pin(self):
        cli_cose, secret = self.set_pin()
        # 9. ChangePIN "1234" -> "5678"
        pin2_enc = aes_encrypt(secret, b"5678".ljust(64, b"\x00"))
        old_hash_enc = aes_encrypt(secret, hashlib.sha256(b"1234").digest()[:16])
        chg_auth = hmac.new(secret, pin2_enc + old_hash_enc, hashlib.sha256).digest()[:16]
        status, _ = self.send_ctap(
            0x06,
            cbor_encode({1: 1, 2: 4, 3: cli_cose, 4: chg_auth, 5: pin2_enc, 6: old_hash_enc}),
        )
        self.assertEqual(status, 0x00)
        new_hash_enc = aes_encrypt(secret, hashlib.sha256(b"5678").digest()[:16])
        status, _ = self.send_ctap(0x06, cbor_encode({1: 1, 2: 5, 3: cli_cose, 6: new_hash_enc}))
        self.assertEqual(status, 0x00)

    def test_storage_error_never_reports_reset_success(self):
        self.register(b"alice")
        self.fail_reset = True
        self.assertEqual(self.send_ctap(7)[0], 0x7f)
        self.assertTrue(self.auth.rk[0].valid)
        self.assertEqual(self.resets, 0)

    def test_reset(self):
        self.register(b"alice")
        self.set_pin()
        cdh_ga = hashlib.sha256(b"assert-rk").digest()
        self.up_result = 2
        self.assertEqual(self.send_ctap(0x07)[0], 0x2d)
        self.assertTrue(self.reset_prompt)
        self.assertTrue(self.auth.rk[0].valid)
        self.assertEqual(self.resets, 0)
        self.up_result = 0
        # 10. Reset rejected after 10 s boot window, accepted within 10 s
        self.uptime = 15000
        status, _ = self.send_ctap(0x07)
        self.assertEqual(status, 0x30)
        self.uptime = 5000
        status, _ = self.send_ctap(0x07)
        self.assertEqual(status, 0x00)
        self.assertEqual(self.resets, 1)
        status, body = self.send_ctap(0x04)
        self.assertFalse(cbor_decode(body)[0][4]["clientPin"])
        status, _ = self.send_ctap(0x02, cbor_encode({1: "example.com", 2: cdh_ga}))
        self.assertEqual(status, 0x2E)

    def register(self, user, name="alice", resident=True):
        request = {
            1: hashlib.sha256(user).digest(), 2: {"id": "example.com"},
            3: {"id": user, "name": name}, 4: [{"alg": -7, "type": "public-key"}],
            7: {"rk": resident},
        }
        status, body = self.send_ctap(1, cbor_encode(request))
        self.assertFalse(self.reset_prompt)
        if self.fail_sign:
            self.assertEqual(status, 0x7f)
            return
        self.assertEqual(status, 0)
        return cbor_decode(body)[0][2][55:119]

    def assertion(self, credential=None, token=None):
        request = {1: "example.com", 2: bytes(32)}
        if credential:
            request[3] = [{"id": credential, "type": "public-key"}]
        if token:
            request[6] = hmac.new(token, request[2], hashlib.sha256).digest()[:16]
            request[7] = 1
        status, body = self.send_ctap(2, cbor_encode(request))
        self.assertEqual(status, 0)
        return cbor_decode(body)[0]

    def test_failed_registration_preserves_existing_account_and_empty_slot(self):
        original = self.register(b"alice")
        self.saved_rks.clear()
        self.fail_sign = True
        self.register(b"alice")
        self.register(b"bob")
        self.fail_sign = False
        self.assertFalse(self.saved_rks)
        result = self.assertion()
        self.assertEqual(result[1]["id"], original)
        self.assertNotIn(5, result)

    def test_allow_list_identifies_only_resident_accounts(self):
        resident = self.register(b"alice")
        other = self.register(b"bob", resident=False)
        self.assertEqual(self.assertion(resident)[4], {"id": b"alice"})
        self.assertNotIn(4, self.assertion(other))

    def test_unicode_truncation(self):
        self.register(b"alice", "a" * 31 + "é")
        self.register(b"bob", "b" * 30 + "éx")
        self.set_pin()
        self.assertEqual(self.assertion(token=self.get_token())[4]["name"], "a" * 31)
        self.assertEqual(cbor_decode(self.send_ctap(8)[1])[0][4]["name"], "b" * 30 + "é")

    def test_next_assertion_timeout_and_renewal(self):
        for uid in (b"a", b"b", b"c"):
            self.register(uid)
        self.assertion()
        self.uptime += 30000
        self.assertEqual(self.send_ctap(8)[0], 0)
        self.uptime += 29000
        self.assertEqual(self.send_ctap(8)[0], 0)
        self.assertion()
        self.uptime += 30001
        self.assertEqual(self.send_ctap(8)[0], 0x30)
        self.assertion()
        self.send_ctap(4)
        self.assertEqual(self.send_ctap(8)[0], 0x30)

    def test_host_client_at_minimum_mtu(self):
        # Exercise the actual CLI, CBOR and ClientPIN with a 20-byte ATT payload.
        test = self
        rx = FidoBleRx()
        writes = []

        class Link:
            services = SimpleNamespace(get_characteristic=lambda _: SimpleNamespace(
                max_write_without_response_size=20))

            async def __aenter__(self):
                return self

            async def __aexit__(self, *args):
                pass

            async def read_gatt_char(self, uuid):
                return b"\x00\x40" if uuid == cli["FIDO_CTRL_POINT_LEN"] else b"\x20"

            async def start_notify(self, uuid, notify):
                self.notify = notify

            async def stop_notify(self, uuid):
                pass

            async def write_gatt_char(self, uuid, data, response):
                if response:
                    test.assertEqual(data, b"\x20")
                    return
                writes.append(len(data))
                test.assertLessEqual(len(data), 20)
                status = test.lib.fido_ble_rx_feed(ctypes.byref(rx), data, len(data))
                if status == 0:
                    return
                test.assertEqual(status, 1)
                body = bytes(rx.buf[:rx.total_len])
                if rx.cmd == cli["CMD_MSG"]:
                    code, result = test.send_ctap(body[0], body[1:])
                    body = bytes([code]) + result
                self.notify(None, bytes([rx.cmd]) + struct.pack(">H", len(body)) + body[:17])
                for seq, start in enumerate(range(17, len(body), 19)):
                    self.notify(None, bytes([seq]) + body[start:start + 19])

        with patch.dict("sys.modules", {"bleak": SimpleNamespace(BleakClient=lambda _: Link())}):
            cli = runpy.run_path(str(ROOT / "host/passkey-ble-poc.py"))
        with contextlib.redirect_stdout(io.StringIO()) as output:
            asyncio.run(cli["run"](SimpleNamespace(address="test", pin="test-pin", rk=True)))
        self.assertIn("GetAssertion OK: flags=0x05", output.getvalue())
        self.assertEqual(max(writes), 20)
        self.assertEqual(self.up_calls, 2)

    def test_firmware_components(self):
        with tempfile.TemporaryDirectory() as tmp:
            for header in ("settings/settings.h", "bluetooth/bluetooth.h", "bluetooth/uuid.h"):
                stub = Path(tmp) / "zephyr" / header
                stub.parent.mkdir(parents=True, exist_ok=True)
                stub.touch()
            binary = Path(tmp) / "components"
            subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-I", tmp, "-I", SRC, Path(__file__).with_name("components.c"),
                            "-o", binary], check=True)
            subprocess.run([binary], check=True)

    def test_ble_framing_fragmentation_and_reassembly(self):
        payload = bytes(range(256))[:120]
        arr = (ctypes.c_uint8 * len(payload))(*payload)
        tx = FidoBleTx()
        self.lib.fido_ble_tx_init(ctypes.byref(tx), 0x83, arr, len(payload))

        rx = FidoBleRx()
        self.lib.fido_ble_rx_reset(ctypes.byref(rx))

        chunks = []
        out = ctypes.create_string_buffer(64)
        while True:
            n = self.lib.fido_ble_tx_next(ctypes.byref(tx), out, 20)
            if n == 0:
                break
            chunks.append(out.raw[:n])
        self.assertGreater(len(chunks), 5)

        for i, chunk in enumerate(chunks):
            st = self.lib.fido_ble_rx_feed(ctypes.byref(rx), chunk, len(chunk))
            self.assertEqual(st, 0 if i < len(chunks) - 1 else 1)
        self.assertEqual(rx.cmd, 0x83)
        self.assertEqual(bytes(rx.buf[: rx.total_len]), payload)


if __name__ == "__main__":
    unittest.main()
