#!/usr/bin/env bash
# Read the left debug firmware's encrypted battery diagnostics via BlueZ.
set -euo pipefail

case "$#:${1-}" in
    0:) uuid=319219d2-ce0e-4ef0-9b1e-c2f31e8986be ;;
    1:--charger|1:--pins|1:--wake) uuid=ec27a97a-0b27-4dee-897b-9162841f97b9 ;;
    1:--faults) uuid=4399354c-c656-4491-aa48-6ab6b8f9de77 ;;
    1:--p109) uuid=82a1058f-3ac8-4dcb-b50b-0a84fdfbd159 ;;
    1:--control|1:--verify-stop|1:--charge|1:--stop|1:--qi-test|1:--sleep-test) uuid=122b16e4-2904-40d1-973e-ab0d508967fd ;;
    2:--limit-80)
        uuid=122b16e4-2904-40d1-973e-ab0d508967fd
        case "$2" in
            default) policy=0 ;;
            on) policy=1 ;;
            off) policy=2 ;;
            *) echo "Use --limit-80 on, off or default" >&2; exit 2 ;;
        esac ;;
    *) echo "Usage: $0 [--charger|--pins|--wake|--sleep-test|--faults|--p109|--control|--verify-stop|--charge|--stop|--qi-test|--limit-80 on|off|default]" >&2; exit 2 ;;
esac
path=$(busctl --system --json=short call org.bluez / \
    org.freedesktop.DBus.ObjectManager GetManagedObjects |
    jq -er --arg uuid "$uuid" '
      .data[0] as $objects |
      [ $objects | to_entries[]
        | select(.value["org.bluez.GattCharacteristic1"].UUID.data == $uuid)
        | .key
        | select($objects[split("/service")[0]]["org.bluez.Device1"].Connected.data == true)
      ] | if length == 1 then .[0]
          elif length == 0 then error("No connected Hatsu with the requested Bluetooth diagnostics")
          else error("Multiple connected Hatsu diagnostic services") end')

read_bytes() {
    busctl --system --json=short call org.bluez "$path" \
        org.bluez.GattCharacteristic1 ReadValue 'a{sv}' 0 |
        jq -er --argjson count "$1" --argjson alt "${2:-$1}" '.data[0] |
            if type == "array" and (length >= $count and length <= $alt) and
            all(.[]; type == "number" and . >= 0 and . <= 255 and . == floor)
            then join(" ") else error("Invalid Hatsu diagnostic response") end'
}

print_faults() {
    local value=$2
    local charge=("none" "input fault" "thermal shutdown" "safety timer expired")
    local ntc=("normal" "reserved" "warm" "cool" "reserved" "cold" "hot" "reserved")
    printf '%s REG09=0x%02X | WATCHDOG_FAULT=%d boost fault=%d charge fault=%s battery overvoltage=%d NTC at read=%s\n' \
        "$1" "$value" "$((value >> 7))" "$((value >> 6 & 1))" "${charge[(value >> 4) & 3]}" \
        "$((value >> 3 & 1))" "${ntc[value & 7]}"
}

if (( $# == 0 )); then
    bytes=$(read_bytes 2)
    read -r lo hi <<< "$bytes"
    printf '%d mV\n' "$((lo + 256 * hi))"
    exit 0
fi

# Save once, then poll only for the result of the asynchronous flash write.
if [[ $1 == --limit-80 ]]; then
    busctl --system call org.bluez "$path" org.bluez.GattCharacteristic1 \
        WriteValue 'aya{sv}' 7 108 105 109 105 116 58 "$policy" 1 type s request
    for _ in {1..15}; do
        bytes=$(read_bytes 22)
        flags=${bytes##* }
        if (( !(flags & 16) )); then
            if (( flags & 32 || (flags >> 1 & 3) != policy )); then
                echo "Could not verify the saved charging policy" >&2
                exit 1
            fi
            printf 'Saved 80%% limit policy: %s (effective=%d)\n' "$2" "$((flags & 1))"
            exit 0
        fi
        sleep 0.2
    done
    echo "Save still pending. Check --control." >&2
    exit 1
fi

# Reads never request a state change. Do not retry writes.
case "$1" in
    --verify-stop) command_bytes=(6 118 101 114 105 102 121) ;;
    --charge) command_bytes=(6 99 104 97 114 103 101) ;;
    --qi-test) command_bytes=(7 113 105 45 116 101 115 116) ;;
    --sleep-test) command_bytes=(10 115 108 101 101 112 45 116 101 115 116) ;;
    --stop) command_bytes=(4 115 116 111 112) ;;
    --control)
        bytes=$(read_bytes 20 22)
        read -r mode reason high status power cfg input current preterm target timer history fault \
            probe lo hi s0 s1 kicks valid source flags <<< "$bytes"
        states=(no-usb idle probing verifying ready charging stopping 'done' locked armed settling replug qi-present qi-loss)
        reasons=(ok io pin power cell fault config phase timeout stalled)
        printf '%s %ds reason=%s P1.09=%d valid=%d' "${states[mode]:-unknown}" \
            "$((s0 + 256*s1))" "${reasons[reason]:-unknown}" "$high" "$valid"
        if (( valid )); then
            printf ' %d mV REG08=%02X REG0A=%02X REG00-05=%02X/%02X/%02X/%02X/%02X/%02X' \
                "$((lo + 256*hi))" "$status" "$power" "$input" "$cfg" "$current" \
                "$preterm" "$target" "$timer"
        fi
        if [[ -n $source ]]; then
            printf ' VBUS=%d P0.05=%d Qi-source=%d Qi-auto=%d' "$((source & 1))" \
                "$((source >> 1 & 1))" "$((source >> 2 & 1))" "$((source >> 3 & 1))"
            if (( source & 128 )); then
                printf ' Qi-awake=%d idle=%d green80=%d' "$((source >> 4 & 1))" \
                    "$((source >> 5 & 1))" "$((source >> 6 & 1))"
            fi
        fi
        if [[ -n $flags ]]; then
            policies=(default on off invalid)
            printf ' limit80=%d policy=%s default=%d pending=%d save-error=%d capped=%d' \
                "$((flags & 1))" "${policies[(flags >> 1) & 3]}" "$((flags >> 3 & 1))" \
                "$((flags >> 4 & 1))" "$((flags >> 5 & 1))" "$((flags >> 6 & 1))"
        fi
        # Older frames leave both capture bits clear and lack byte validity.
        case $((probe & 0xa0)) in
            128) printf ' REG09 capture=unavailable' ;;
             32) printf ' REG09 capture=%02X/unavailable' "$history" ;;
            160) printf ' REG09 capture=%02X/%02X' "$history" "$fault" ;;
              *) printf ' REG09 capture=unknown' ;;
        esac
        printf ' probe=%02X watchdog=%d\n' "$((probe & ~0xa0))" "$kicks"
        exit 0 ;;
esac
if [[ -v command_bytes[0] ]]; then
    exec busctl --system call org.bluez "$path" org.bluez.GattCharacteristic1 \
        WriteValue 'aya{sv}' "${command_bytes[@]}" 1 type s request
fi

if [[ $1 == --p109 ]]; then
    # Read-only. Never start a hardware test from a status command.
    bytes=$(read_bytes 20)
    read -r state before limited active last after power samples r0 r2 r3 restored \
        b0 b1 l0 l1 a0 a1 t0 t1 <<< "$bytes"
    states=(idle pending complete precheck-failed limits-failed aborted stop-unconfirmed restore-failed)
    printf 'P1.09 %s\n' "${states[state]:-unknown}"
    if (( state < 2 )); then exit 0; fi
    printf 'REG08 before=%02X limited=%02X active=%02X last=%02X after=%02X REG0A last=%02X\n' \
        "$before" "$limited" "$active" "$last" "$after" "$power"
    printf 'REG00/02/03 limited=%02X/%02X/%02X restored=%d samples=%d elapsed=%d ms\n' \
        "$r0" "$r2" "$r3" "$restored" "$samples" "$((t0 + 256*t1))"
    printf 'Cell mV before=%d low=%d after=%d (zero means unavailable)\n' \
        "$((b0 + 256*b1))" "$((l0 + 256*l1))" "$((a0 + 256*a1))"
    exit "$((state != 2 || restored != 1))"
fi

if [[ $1 == --faults ]]; then
    # Only the first request schedules I2C. Subsequent requests read the cached pair.
    for _ in {1..10}; do
        bytes=$(read_bytes 3)
        read -r result history current <<< "$bytes"
        case "$result" in
            1) sleep 0.25 ;;
            2) print_faults "History" "$history"
               print_faults "At capture (once per boot)" "$current"
               exit 0 ;;
            3) echo "Charger ID check failed, REG09 untouched" >&2; exit 1 ;;
            4) echo "REG09 history read failed, latch state unknown" >&2; exit 1 ;;
            5) print_faults "History" "$history"
               echo "REG09 current read failed" >&2; exit 1 ;;
            *) echo "Unknown fault capture status" >&2; exit 1 ;;
        esac
    done
    echo "Fault capture still pending" >&2
    exit 1
fi

bytes=$(read_bytes 12 22)
read -ra fields <<< "$bytes"
if (( ${#fields[@]} != 12 && (${#fields[@]} != 22 ||
    ((fields[12] != 81 || fields[13] > 31) && (fields[12] != 87 || fields[13] > 127))) )); then
    echo "Invalid Hatsu charger extension" >&2
    exit 1
fi
if [[ $1 == --wake ]]; then
    if (( ${#fields[@]} != 22 || fields[12] != 87 )); then
        echo "This build has no Qi wake report" >&2
        exit 1
    fi
    flags=${fields[13]}
    printf 'reset=0x%08X marker=%d latch04=%d accepted=%d P0.04=%d eligible=%d test-build=%d short=%d uptime=%ds\n' \
        "$((fields[14] | fields[15]<<8 | fields[16]<<16 | fields[17]<<24))" \
        "$((flags & 1))" "$((flags >> 1 & 1))" "$((flags >> 2 & 1))" "$((flags >> 3 & 1))" \
        "$((flags >> 4 & 1))" "$((flags >> 5 & 1))" "$((flags >> 6 & 1))" \
        "$((fields[18] | fields[19]<<8 | fields[20]<<16 | fields[21]<<24))"
    exit 0
fi
if [[ $1 == --pins ]]; then
    if (( ${#fields[@]} != 22 || fields[12] != 81 )); then
        echo "This build has no Qi pin trace" >&2
        exit 1
    fi
    flags=${fields[13]}
    if (( (flags & 28) != 4 )); then
        printf 'Pin trace inactive (setup/read error=%d noise limit=%d)\n' \
            "$((flags >> 3 & 1))" "$((flags >> 4 & 1))" >&2
        exit 1
    fi
    printf 'P0.04=%d edges=%d low_us=%d P0.25=%d edges=%d low_us=%d\n' \
        "$((flags & 1))" "$((fields[14] + 256*fields[15]))" "$((fields[16] + 256*fields[17]))" \
        "$((flags >> 1 & 1))" "$((fields[18] + 256*fields[19]))" "$((fields[20] + 256*fields[21]))"
    exit 0
fi
read -r result id status power r0 r1 r2 r3 r4 r5 r6 r7 _ <<< "$bytes"
case "$result" in
    1) ;;
    2) echo "Cannot read charger ID at 0x6B" >&2; exit 1 ;;
    3) printf 'Unexpected charger ID 0x%02X at 0x6B\n' "$id" >&2; exit 1 ;;
    4) printf 'Charger ID 0x%02X, incomplete register read\n' "$id" >&2; exit 1 ;;
    *) echo "Unknown charger result" >&2; exit 1 ;;
esac
if (( (id & 0x7c) != 0x14 )); then
    echo "Invalid SGM41511 ID" >&2
    exit 1
fi

# SGM41511 register tables 5–16. PSEL indicates an input class, not the connector.
phase=("disabled" "pre-charge" "fast charge (CC/CV)" "terminated")
input=("none" "USB SDP" "adapter" "reserved" "reserved" "reserved" "reserved" "OTG")
ichg=$((r2 & 63))
vreg=$((r4 >> 3))
printf 'SGM41511 ID 0x%02X | phase %s | input class %s\n' \
    "$id" "${phase[(status >> 3) & 3]}" "${input[status >> 5]}"
printf 'Power good=%d VBUS good=%d overvoltage=%d VSYS minimum=%d top-off=%d\n' \
    "$((status >> 2 & 1))" "$((power >> 7))" "$((power >> 2 & 1))" "$((status & 1))" "$((power >> 3 & 1))"
printf 'Active limiting: input voltage=%d input current=%d thermal=%d\n' \
    "$((power >> 6 & 1))" "$((power >> 5 & 1))" "$((status >> 1 & 1))"
printf 'Config: charge enable=%d high impedance=%d OTG=%d BATFET disable=%d safety timer=%d\n' \
    "$((r1 >> 4 & 1))" "$((r0 >> 7))" "$((r1 >> 5 & 1))" "$((r7 >> 5 & 1))" "$((r5 >> 3 & 1))"
printf 'Configured input limit %d mA | VINDPM setting %d mV\n' \
    "$((100 + 100 * (r0 & 31)))" "$((3900 + 100 * (r6 & 15)))"
printf 'Configured fast charge %d mA | voltage limit %d mV | termination setting %d mA\n' \
    "$((60 * (ichg > 50 ? 50 : ichg)))" "$((vreg == 15 ? 4352 : 3856 + 32 * (vreg > 24 ? 24 : vreg)))" \
    "$((60 + 60 * (r3 & 15)))"
printf 'REG00-08,0A,0B: %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\n' \
    "$r0" "$r1" "$r2" "$r3" "$r4" "$r5" "$r6" "$r7" "$status" "$power" "$id"
