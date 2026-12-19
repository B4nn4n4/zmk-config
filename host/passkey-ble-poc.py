#!/usr/bin/env python3
"""
BLE FIDO2/CTAP2 POC test client for ZMK keyboards (service 0xFFFD).

Requires: python3 + bleak (`pip install bleak` or `nix-shell -p python3Packages.bleak`).
Usage:
    python3 host/passkey-ble-poc.py <BLE_ADDRESS>
"""

import asyncio
import hashlib
import struct
import sys

from bleak import BleakClient

FIDO_CTRL_POINT = "f1d0fff1-deaa-ecee-b42f-c9ba7ed623bb"
FIDO_STATUS = "f1d0fff2-deaa-ecee-b42f-c9ba7ed623bb"
FIDO_CTRL_POINT_LEN = "f1d0fff3-deaa-ecee-b42f-c9ba7ed623bb"
FIDO_SVC_REV_BITFIELD = "f1d0fff4-deaa-ecee-b42f-c9ba7ed623bb"

CMD_PING = 0x81
CMD_KEEPALIVE = 0x82
CMD_MSG = 0x83
CMD_ERROR = 0xBF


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


async def run(address: str):
    async with BleakClient(address) as client:
        cp_len = struct.unpack(">H", await client.read_gatt_char(FIDO_CTRL_POINT_LEN))[0]
        rev = await client.read_gatt_char(FIDO_SVC_REV_BITFIELD)
        print(f"Connected: controlPointLength={cp_len}, serviceRevision=0x{rev.hex()}")
        await client.write_gatt_char(FIDO_SVC_REV_BITFIELD, b"\x20", response=True)

        session = FidoBleSession(client, min(cp_len, 64))
        await client.start_notify(FIDO_STATUS, session.on_notify)

        # 1. PING
        cmd, data = await session.exchange(CMD_PING, b"hatsu-passkey-ping")
        assert cmd == CMD_PING and data == b"hatsu-passkey-ping", (cmd, data)
        print("1. PING OK")

        # 2. GetInfo
        cmd, data = await session.exchange(CMD_MSG, b"\x04")
        assert cmd == CMD_MSG and data[0] == 0x00, (cmd, data)
        info, _ = cbor_decode(data[1:])
        print(f"2. GetInfo OK: versions={info[1]} aaguid={info[3]!r} options={info[4]}")

        # 3. MakeCredential
        print("3. MakeCredential (rp=hatsu.local)...")
        cdh_reg = hashlib.sha256(b"poc-register").digest()
        mc_req = cbor_encode(
            {
                1: cdh_reg,
                2: {"id": "hatsu.local", "name": "Hatsu POC"},
                3: {"id": b"poc-user", "name": "user"},
                4: [{"type": "public-key", "alg": -7}],
            }
        )
        cmd, data = await session.exchange(CMD_MSG, b"\x01" + mc_req)
        assert cmd == CMD_MSG and data[0] == 0x00, f"MakeCredential failed: 0x{data[0]:02x}"
        mc_resp, _ = cbor_decode(data[1:])
        auth_data = mc_resp[2]
        cred_len = struct.unpack(">H", auth_data[53:55])[0]
        cred_id = auth_data[55 : 55 + cred_len]
        print(f"   MakeCredential OK: fmt={mc_resp[1]} cred_id={cred_id.hex()[:24]}...")

        # 4. GetAssertion
        print("4. GetAssertion (rp=hatsu.local)...")
        cdh_auth = hashlib.sha256(b"poc-assert").digest()
        ga_req = cbor_encode(
            {
                1: "hatsu.local",
                2: cdh_auth,
                3: [{"type": "public-key", "id": cred_id}],
            }
        )
        cmd, data = await session.exchange(CMD_MSG, b"\x02" + ga_req)
        assert cmd == CMD_MSG and data[0] == 0x00, f"GetAssertion failed: 0x{data[0]:02x}"
        ga_resp, _ = cbor_decode(data[1:])
        sign_count = struct.unpack(">I", ga_resp[2][33:37])[0]
        print(f"   GetAssertion OK: signCount={sign_count} sig_len={len(ga_resp[3])}")

        await client.stop_notify(FIDO_STATUS)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print(f"Usage: {sys.argv[0]} <BLE_ADDRESS>", file=sys.stderr)
        sys.exit(2)
    asyncio.run(run(sys.argv[1]))
