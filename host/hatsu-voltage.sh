#!/usr/bin/env bash
# Read the left debug firmware's encrypted cell voltage via BlueZ.
set -euo pipefail

uuid=319219d2-ce0e-4ef0-9b1e-c2f31e8986be
path=$(busctl --system --json=short call org.bluez / \
    org.freedesktop.DBus.ObjectManager GetManagedObjects |
    jq -er --arg uuid "$uuid" '
      .data[0] as $objects |
      [ $objects | to_entries[]
        | select(.value["org.bluez.GattCharacteristic1"].UUID.data == $uuid)
        | .key
        | select($objects[split("/service")[0]]["org.bluez.Device1"].Connected.data == true)
      ] | if length == 1 then .[0]
          elif length == 0 then error("No connected Hatsu with Bluetooth voltage diagnostics")
          else error("Multiple connected Hatsu voltage services") end')

busctl --system --json=short call org.bluez "$path" \
    org.bluez.GattCharacteristic1 ReadValue 'a{sv}' 0 |
    jq -er '.data[0] | if length == 2 then
              "\(.[0] + 256 * .[1]) mV"
            else error("Invalid Hatsu voltage response") end'
