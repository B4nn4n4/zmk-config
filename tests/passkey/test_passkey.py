"""Host unit tests for src/passkey_cbor.c and src/passkey_ctap2.c."""

import ctypes
import hashlib
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "src"

# Minimal NIST P-256 arithmetic for self-contained ECDSA sign/verify tests.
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
    # Deterministic nonce for reproducible tests.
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


# Minimal Python CBOR encoder/decoder for tests (no external pip deps).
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


RANDOM_CB = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t)
SHA256_CB = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t, ctypes.POINTER(ctypes.c_uint8))
PUBKEY_CB = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.POINTER(ctypes.c_uint8), ctypes.POINTER(ctypes.c_uint8))
SIGN_CB = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.POINTER(ctypes.c_uint8), ctypes.POINTER(ctypes.c_uint8))
UP_CB = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p)
COUNT_CB = ctypes.CFUNCTYPE(ctypes.c_uint32, ctypes.c_void_p)


class PasskeyOps(ctypes.Structure):
    _fields_ = [
        ("ctx", ctypes.c_void_p),
        ("random_bytes", RANDOM_CB),
        ("sha256", SHA256_CB),
        ("p256_public_key", PUBKEY_CB),
        ("p256_sign_hash", SIGN_CB),
        ("wait_user_presence", UP_CB),
        ("next_sign_count", COUNT_CB),
    ]


class PasskeyAuthenticator(ctypes.Structure):
    _fields_ = [
        ("master_key", ctypes.c_uint8 * 32),
        ("aaguid", ctypes.c_uint8 * 16),
        ("master_key_ready", ctypes.c_bool),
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
        self.up_calls = 0

        def random_cb(_ctx, out, length):
            self.rand_seed += 1
            data = hashlib.sha256(f"rng-{self.rand_seed}".encode()).digest()
            for i in range(length):
                out[i] = data[i % len(data)]
            return True

        def sha256_cb(_ctx, data, length, out):
            raw = ctypes.string_at(data, length)
            digest = hashlib.sha256(raw).digest()
            ctypes.memmove(out, digest, 32)
            return True

        def pubkey_cb(_ctx, priv, pub_x, pub_y):
            d = int.from_bytes(ctypes.string_at(priv, 32), "big")
            x, y = p256_mul(d)
            ctypes.memmove(pub_x, x.to_bytes(32, "big"), 32)
            ctypes.memmove(pub_y, y.to_bytes(32, "big"), 32)
            return True

        def sign_cb(_ctx, priv, h, out):
            sig = p256_sign_hash(ctypes.string_at(priv, 32), ctypes.string_at(h, 32))
            ctypes.memmove(out, sig, 64)
            return True

        def up_cb(_ctx):
            self.up_calls += 1
            return self.up_result

        def count_cb(_ctx):
            self.sign_count += 1
            return self.sign_count

        self._cbs = (
            RANDOM_CB(random_cb),
            SHA256_CB(sha256_cb),
            PUBKEY_CB(pubkey_cb),
            SIGN_CB(sign_cb),
            UP_CB(up_cb),
            COUNT_CB(count_cb),
        )
        self.auth = PasskeyAuthenticator()
        master = hashlib.sha256(b"hatsu-test-master-key").digest()
        aaguid = b"HATSU-PASSKEY01\x00"
        ctypes.memmove(self.auth.master_key, master, 32)
        ctypes.memmove(self.auth.aaguid, aaguid, 16)
        self.auth.master_key_ready = True
        self.auth.ops = PasskeyOps(None, *self._cbs)

    def send_ctap(self, cmd, payload=b""):
        req = bytes([cmd]) + payload
        out = ctypes.create_string_buffer(1024)
        n = self.lib.passkey_ctap2_handle(ctypes.byref(self.auth), req, len(req), out, len(out))
        self.assertGreaterEqual(n, 1)
        return out.raw[0], out.raw[1:n]

    def test_get_info(self):
        status, body = self.send_ctap(0x04)
        self.assertEqual(status, 0x00)
        info, end = cbor_decode(body)
        self.assertEqual(end, len(body))
        self.assertEqual(info[1], ["FIDO_2_0"])
        self.assertEqual(info[3], b"HATSU-PASSKEY01\x00")
        self.assertEqual(info[4], {"rk": False, "up": True})
        self.assertEqual(info[5], 1024)

    def test_make_credential_and_get_assertion_roundtrip(self):
        cdh_reg = hashlib.sha256(b"client-data-register").digest()
        req = cbor_encode(
            {
                1: cdh_reg,
                2: {"id": "example.com", "name": "Example"},
                3: {"id": b"user-1", "name": "alice"},
                4: [{"type": "public-key", "alg": -7}],
            }
        )
        status, body = self.send_ctap(0x01, req)
        self.assertEqual(status, 0x00)
        self.assertEqual(self.up_calls, 1)

        resp, end = cbor_decode(body)
        self.assertEqual(end, len(body))
        self.assertEqual(resp[1], "packed")
        auth_data = resp[2]
        att_stmt = resp[3]
        self.assertEqual(att_stmt["alg"], -7)

        self.assertEqual(auth_data[:32], hashlib.sha256(b"example.com").digest())
        self.assertEqual(auth_data[32], 0x41)
        self.assertEqual(struct.unpack(">I", auth_data[33:37])[0], 1)
        self.assertEqual(auth_data[37:53], b"HATSU-PASSKEY01\x00")
        cred_len = struct.unpack(">H", auth_data[53:55])[0]
        self.assertEqual(cred_len, 64)
        cred_id = auth_data[55 : 55 + cred_len]
        cose_key, key_end = cbor_decode(auth_data, 55 + cred_len)
        self.assertEqual(key_end, len(auth_data))
        self.assertEqual(cose_key[1], 2)
        self.assertEqual(cose_key[3], -7)
        self.assertEqual(cose_key[-1], 1)
        pub_x, pub_y = cose_key[-2], cose_key[-3]

        # Verify self-attestation signature
        reg_hash = hashlib.sha256(auth_data + cdh_reg).digest()
        self.assertTrue(p256_verify_der(pub_x, pub_y, reg_hash, att_stmt["sig"]))

        # excludeList rejects existing credential
        excl_req = cbor_encode(
            {
                1: cdh_reg,
                2: {"id": "example.com"},
                3: {"id": b"user-1"},
                4: [{"type": "public-key", "alg": -7}],
                5: [{"type": "public-key", "id": cred_id}],
            }
        )
        status, _ = self.send_ctap(0x01, excl_req)
        self.assertEqual(status, 0x19)

        # GetAssertion with matching rpId + cred_id
        cdh_auth = hashlib.sha256(b"client-data-assert").digest()
        ga_req = cbor_encode(
            {
                1: "example.com",
                2: cdh_auth,
                3: [{"type": "public-key", "id": cred_id}],
            }
        )
        status, body = self.send_ctap(0x02, ga_req)
        self.assertEqual(status, 0x00)
        ga_resp, end = cbor_decode(body)
        self.assertEqual(end, len(body))
        self.assertEqual(ga_resp[1], {"id": cred_id, "type": "public-key"})
        ga_ad = ga_resp[2]
        self.assertEqual(len(ga_ad), 37)
        self.assertEqual(ga_ad[32], 0x01)
        self.assertEqual(struct.unpack(">I", ga_ad[33:37])[0], 2)
        auth_hash = hashlib.sha256(ga_ad + cdh_auth).digest()
        self.assertTrue(p256_verify_der(pub_x, pub_y, auth_hash, ga_resp[3]))

        # Wrong rpId must not match credential
        wrong_rp = cbor_encode(
            {
                1: "evil.example",
                2: cdh_auth,
                3: [{"type": "public-key", "id": cred_id}],
            }
        )
        status, _ = self.send_ctap(0x02, wrong_rp)
        self.assertEqual(status, 0x2E)

        # Tampered MAC must not match credential
        tampered = cred_id[:-1] + bytes([cred_id[-1] ^ 0x01])
        bad_mac = cbor_encode(
            {
                1: "example.com",
                2: cdh_auth,
                3: [{"type": "public-key", "id": tampered}],
            }
        )
        status, _ = self.send_ctap(0x02, bad_mac)
        self.assertEqual(status, 0x2E)

    def test_up_cancel_and_timeout_and_unsupported_options(self):
        cdh = hashlib.sha256(b"cdh").digest()
        base = {
            1: cdh,
            2: {"id": "example.com"},
            3: {"id": b"u"},
            4: [{"type": "public-key", "alg": -7}],
        }
        self.up_result = 2  # CANCELLED
        status, _ = self.send_ctap(0x01, cbor_encode(base))
        self.assertEqual(status, 0x2D)

        self.up_result = 1  # TIMEOUT
        status, _ = self.send_ctap(0x01, cbor_encode(base))
        self.assertEqual(status, 0x2F)

        self.up_result = 0
        rk_req = {**base, 7: {"rk": True}}
        status, _ = self.send_ctap(0x01, cbor_encode(rk_req))
        self.assertEqual(status, 0x2B)

        rs256_req = {**base, 4: [{"type": "public-key", "alg": -257}]}
        status, _ = self.send_ctap(0x01, cbor_encode(rs256_req))
        self.assertEqual(status, 0x26)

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
            if i < len(chunks) - 1:
                self.assertEqual(st, 0)  # INCOMPLETE
            else:
                self.assertEqual(st, 1)  # COMPLETE
        self.assertEqual(rx.cmd, 0x83)
        self.assertEqual(rx.total_len, len(payload))
        self.assertEqual(bytes(rx.buf[: rx.total_len]), payload)

        # Out-of-order continuation returns INVALID_SEQ (0x04)
        self.assertEqual(self.lib.fido_ble_rx_feed(ctypes.byref(rx), chunks[1], len(chunks[1])), 3)
        self.assertEqual(rx.error_code, 0x04)

        # CANCEL command returns RX_CANCEL (2)
        self.assertEqual(self.lib.fido_ble_rx_feed(ctypes.byref(rx), b"\xbe\x00\x00", 3), 2)


if __name__ == "__main__":
    unittest.main()
