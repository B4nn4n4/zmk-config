#!/usr/bin/env python3
"""
BLE FIDO2/CTAP2 POC test client for ZMK keyboards (service 0xFFFD).

Supports GetInfo, ClientPIN v1 (--pin), discoverable credentials (--rk),
MakeCredential, and GetAssertion.

Requires: python3 + bleak (and cryptography when using --pin).
Example:
    nix-shell -p python3Packages.bleak python3Packages.cryptography --run \
        "python3 host/passkey-ble-poc.py <BLE_ADDRESS> --pin 1234 --rk"
"""

import argparse
import asyncio
import hashlib
import hmac
import struct

from bleak import BleakClient

FIDO_CTRL_POINT = "f1d0fff1-deaa-ecee-b42f-c9ba7ed623bb"
FIDO_STATUS = "f1d0fff2-deaa-ecee-b42f-c9ba7ed623bb"
FIDO_CTRL_POINT_LEN = "f1d0fff3-deaa-ecee-b42f-c9ba7ed623bb"
FIDO_SVC_REV_BITFIELD = "f1d0fff4-deaa-ecee-b42f-c9ba7ed623bb"

CMD_PING = 0x81
CMD_KEEPALIVE = 0x82
CMD_MSG = 0x83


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
    major, ai = ib >> 5, ib & 0x1F
    if ai < 24:
        val = ai
    elif ai == 24:
        val, pos = data[pos], pos + 1
    elif ai == 25:
        val, pos = struct.unpack(">H", data[pos : pos + 2])[0], pos + 2
    elif ai == 26:
        val, pos = struct.unpack(">I", data[pos : pos + 4])[0], pos + 4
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
    if major == 7 and val in (20, 21):
        return val == 21, pos
    raise ValueError(f"Unsupported CBOR major={major} val={val}")


class FidoBleSession:
    def __init__(self, client, chunk_len):
        self.client = client
        self.chunk_len = chunk_len
        self._buf = bytearray()
        self._cmd = None
        self._total = 0
        self._seq = 0
        self._up_notified = False
        self._done = None

    def on_notify(self, _sender, data: bytearray):
        if not data:
            return
        head = data[0]
        if head & 0x80:
            cmd = head
            total = (data[1] << 8) | data[2]
            body = bytes(data[3 : 3 + total])
            if cmd == CMD_KEEPALIVE:
                if body == b"\x02" and not self._up_notified:
                    print("  -> Press any key on the keyboard to confirm User Presence...")
                    self._up_notified = True
                return
            self._cmd = cmd
            self._total = total
            self._seq = 0
            self._buf = bytearray(body)
        else:
            if head != self._seq:
                if self._done and not self._done.done():
                    self._done.set_exception(RuntimeError(f"Bad seq {head}, expected {self._seq}"))
                return
            self._seq += 1
            rem = self._total - len(self._buf)
            self._buf.extend(data[1 : 1 + rem])

        if self._cmd is not None and len(self._buf) >= self._total:
            res = (self._cmd, bytes(self._buf[: self._total]))
            self._cmd = None
            if self._done and not self._done.done():
                self._done.set_result(res)

    async def exchange(self, cmd, payload: bytes):
        self._up_notified = False
        self._done = asyncio.get_running_loop().create_future()

        first_cap = self.chunk_len - 3
        first = bytes([cmd, (len(payload) >> 8) & 0xFF, len(payload) & 0xFF]) + payload[:first_cap]
        await self.client.write_gatt_char(FIDO_CTRL_POINT, first, response=False)

        offset = len(payload[:first_cap])
        seq = 0
        while offset < len(payload):
            chunk = bytes([seq]) + payload[offset : offset + self.chunk_len - 1]
            await self.client.write_gatt_char(FIDO_CTRL_POINT, chunk, response=False)
            offset += self.chunk_len - 1
            seq += 1

        return await asyncio.wait_for(self._done, timeout=35.0)


async def get_pin_token(session: FidoBleSession, pin: str, pin_already_set: bool) -> bytes:
    from cryptography.hazmat.primitives.asymmetric import ec
    from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

    cmd, data = await session.exchange(CMD_MSG, b"\x06" + cbor_encode({1: 1, 2: 2}))
    assert cmd == CMD_MSG and data[0] == 0x00, f"getKeyAgreement failed: 0x{data[0]:02x}"
    dev_cose = cbor_decode(data[1:])[0][1]
    dev_pub = ec.EllipticCurvePublicNumbers(
        int.from_bytes(dev_cose[-2], "big"),
        int.from_bytes(dev_cose[-3], "big"),
        ec.SECP256R1(),
    ).public_key()

    cli_priv = ec.generate_private_key(ec.SECP256R1())
    cli_nums = cli_priv.public_key().public_numbers()
    cli_cose = {
        1: 2,
        3: -25,
        -1: 1,
        -2: cli_nums.x.to_bytes(32, "big"),
        -3: cli_nums.y.to_bytes(32, "big"),
    }
    shared_secret = hashlib.sha256(cli_priv.exchange(ec.ECDH(), dev_pub)).digest()

    def aes_enc(plain: bytes) -> bytes:
        enc = Cipher(algorithms.AES(shared_secret), modes.CBC(b"\x00" * 16)).encryptor()
        return enc.update(plain) + enc.finalize()

    def aes_dec(ct: bytes) -> bytes:
        dec = Cipher(algorithms.AES(shared_secret), modes.CBC(b"\x00" * 16)).decryptor()
        return dec.update(ct) + dec.finalize()

    if not pin_already_set:
        padded = pin.encode("utf-8").ljust(64, b"\x00")
        pin_enc = aes_enc(padded)
        pin_auth = hmac.new(shared_secret, pin_enc, hashlib.sha256).digest()[:16]
        cmd, data = await session.exchange(
            CMD_MSG, b"\x06" + cbor_encode({1: 1, 2: 3, 3: cli_cose, 4: pin_auth, 5: pin_enc})
        )
        assert cmd == CMD_MSG and data[0] == 0x00, f"setPIN failed: 0x{data[0]:02x}"
        print("   setPIN OK")

    pin_hash_enc = aes_enc(hashlib.sha256(pin.encode("utf-8")).digest()[:16])
    cmd, data = await session.exchange(
        CMD_MSG, b"\x06" + cbor_encode({1: 1, 2: 5, 3: cli_cose, 6: pin_hash_enc})
    )
    assert cmd == CMD_MSG and data[0] == 0x00, f"getPINToken failed: 0x{data[0]:02x}"
    token = aes_dec(cbor_decode(data[1:])[0][2])
    print("   getPINToken OK")
    return token


async def run(args):
    async with BleakClient(args.address) as client:
        cp_len = struct.unpack(">H", await client.read_gatt_char(FIDO_CTRL_POINT_LEN))[0]
        rev = await client.read_gatt_char(FIDO_SVC_REV_BITFIELD)
        print(f"Connected: controlPointLength={cp_len}, serviceRevision=0x{rev.hex()}")
        await client.write_gatt_char(FIDO_SVC_REV_BITFIELD, b"\x20", response=True)

        control = client.services.get_characteristic(FIDO_CTRL_POINT)
        chunk_len = min(cp_len, control.max_write_without_response_size)
        if chunk_len < 20:
            raise RuntimeError(f"FIDO BLE requires 20-byte writes, got {chunk_len}")
        session = FidoBleSession(client, chunk_len)
        await client.start_notify(FIDO_STATUS, session.on_notify)

        cmd, data = await session.exchange(CMD_PING, b"hatsu-passkey-ping")
        assert cmd == CMD_PING and data == b"hatsu-passkey-ping", (cmd, data)
        print("1. PING OK")

        cmd, data = await session.exchange(CMD_MSG, b"\x04")
        assert cmd == CMD_MSG and data[0] == 0x00, (cmd, data)
        info = cbor_decode(data[1:])[0]
        print(f"2. GetInfo OK: versions={info[1]} options={info[4]} pinProtocols={info.get(6)}")

        pin_token = None
        if args.pin:
            print("3. ClientPIN...")
            pin_token = await get_pin_token(session, args.pin, info[4].get("clientPin", False))

        print(f"4. MakeCredential (rp=hatsu.local, rk={args.rk})...")
        cdh_reg = hashlib.sha256(b"poc-register").digest()
        mc_map = {
            1: cdh_reg,
            2: {"id": "hatsu.local", "name": "Hatsu POC"},
            3: {"id": b"poc-user", "name": "user"},
            4: [{"type": "public-key", "alg": -7}],
        }
        if args.rk:
            mc_map[7] = {"rk": True}
        if pin_token:
            mc_map[8] = hmac.new(pin_token, cdh_reg, hashlib.sha256).digest()[:16]
            mc_map[9] = 1

        cmd, data = await session.exchange(CMD_MSG, b"\x01" + cbor_encode(mc_map))
        assert cmd == CMD_MSG and data[0] == 0x00, f"MakeCredential failed: 0x{data[0]:02x}"
        mc_resp = cbor_decode(data[1:])[0]
        auth_data = mc_resp[2]
        cred_len = struct.unpack(">H", auth_data[53:55])[0]
        cred_id = auth_data[55 : 55 + cred_len]
        print(
            f"   MakeCredential OK: flags=0x{auth_data[32]:02x} cred_id={cred_id.hex()[:24]}..."
        )

        print(f"5. GetAssertion (rp=hatsu.local, discoverable={args.rk})...")
        cdh_auth = hashlib.sha256(b"poc-assert").digest()
        ga_map = {1: "hatsu.local", 2: cdh_auth}
        if not args.rk:
            ga_map[3] = [{"type": "public-key", "id": cred_id}]
        if pin_token:
            ga_map[6] = hmac.new(pin_token, cdh_auth, hashlib.sha256).digest()[:16]
            ga_map[7] = 1

        cmd, data = await session.exchange(CMD_MSG, b"\x02" + cbor_encode(ga_map))
        assert cmd == CMD_MSG and data[0] == 0x00, f"GetAssertion failed: 0x{data[0]:02x}"
        ga_resp = cbor_decode(data[1:])[0]
        sign_count = struct.unpack(">I", ga_resp[2][33:37])[0]
        print(
            f"   GetAssertion OK: flags=0x{ga_resp[2][32]:02x} signCount={sign_count} user={ga_resp.get(4)}"
        )

        await client.stop_notify(FIDO_STATUS)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("address", help="BLE MAC address of the keyboard")
    parser.add_argument("--pin", help="Set/use CTAP2 ClientPIN (4..63 chars)")
    parser.add_argument("--rk", action="store_true", help="Register and assert discoverable passkey")
    asyncio.run(run(parser.parse_args()))
