#!/usr/bin/env bash
# Usage: ./flash.sh [jlink|stlink]
# Defaults to auto-detecting a connected debugger.

set -e

# First-time installation only. Fail before starting a debugger if the exact
# bundled image cannot be read and verified against its expected digest.
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
image=angry_miao_hatsu_bootloader-0.8.0_nosd.hex
expected=4b7764ad1d4f99280bc74c86636a3174b051fc8474859c9ed527931aad654e68
if command -v sha256sum >/dev/null; then
    digest=$(sha256sum "$image")
else
    digest=$(shasum -a 256 "$image")
fi
if [ "${digest%% *}" != "$expected" ]; then
    echo "Bootloader SHA-256 mismatch. Aborting before recovery." >&2
    exit 1
fi

adapter="$1"

if [ -z "$adapter" ]; then
    if lsusb | grep -qi "1366:"; then
        adapter="jlink"
    elif lsusb | grep -qi "0483:3748"; then
        adapter="stlink"
    else
        echo "No supported debugger found. Plug in a J-Link or ST-Link." >&2
        exit 1
    fi
    echo "Auto-detected debugger: $adapter"
fi

if [ "$adapter" = "jlink" ]; then
    # Newer Hatsu firmware enables APPROTECT (access port protection).
    # nrf52_recover (run inside flash_bootloader) mass-erases the chip and
    # clears APPROTECT. This destroys the OEM firmware permanently.
    openocd -f "interface/jlink.cfg" -f "angry_miao.cfg" \
        -c "transport select swd; source [find target/nrf52.cfg]; init; sleep 2000; flash_bootloader $image;"
elif [ "$adapter" = "stlink" ]; then
    # NOTE: ST-Link with dapdirect_swd cannot recover a chip with APPROTECT
    # enabled ("Could not find MEM-AP to control the core"). If you hit that
    # error, use a J-Link instead.
    openocd -f "interface/stlink-dap.cfg" -f "angry_miao.cfg" \
        -c "transport select dapdirect_swd; source [find target/nrf52.cfg]; init; sleep 2000; flash_bootloader $image;"
else
    echo "Unknown adapter '$adapter'. Use 'jlink' or 'stlink'." >&2
    exit 1
fi
