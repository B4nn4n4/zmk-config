# zmk-config

This repository builds ZMK firmware for three split keyboards. `config/west.yml`
tracks upstream ZMK `main`. Use the board-specific matrices and edit the shared
keymaps in place. Preserve the Hatsu and Tractyl keymap symlinks.

- **Angry Miao Hatsu** — `build-hatsu.yaml` targets `hatsu_left//zmk` and
  `hatsu_right//zmk`, with a separate `settings_reset` image for each half.
  The standard left build pairs `studio-rpc-usb-uart` with `config/hatsu_left.conf`.
  `config/hatsu_right.keymap` links to `config/hatsu_left.keymap`.
- **Corneish Zen v2** — `build-zen.yaml` targets `corneish_zen_left//zmk` and
  `corneish_zen_right//zmk`. Both use `config/corneish_zen.keymap`.
- **Tractyl** — `build-tractyl.yaml` targets `nice_nano//zmk` with the
  `tracktyl_left` and `tracktyl_right` shields. Both half keymaps link to
  `config/tracktyl.keymap`. Keep the `tracktyl` spelling in paths and shield IDs.

## Build routing and local checks

- Keep `.github/workflows/build-all.yml` as the only automatic entry point.
  `.github/build-filters.yml` selects affected boards. Shared changes and manual
  Build All runs select all three once, even when board filters overlap.
  The three board workflows accept only `workflow_call` and `workflow_dispatch`.
- Preserve the Hatsu → Zen → Tractyl dependency chain and explicit status checks.
  Upstream artifact merges use run-wide inputs. Skipped boards must allow later
  selections to run. Failure or cancellation must stop later pipelines.
- Keep shared sources, bindings, headers and build inputs in the shared filter.
  Check routing locally with Python 3 and PyYAML. The battery suites also need
  GCC. Run each suite separately from the repository root.

```sh
python3 -B -m unittest discover -s tests -v
python3 -B -m unittest discover -s tests/usb_battery -v
python3 -B -m unittest discover -s tests/split_battery -v
```

These host tests cover routing and battery logic. Report firmware builds and
hardware checks separately.

## Hatsu flashing and recovery

- Match the artifact to the board, half and revision. For a normal update, hold
  SYSTEM and press the QWERTY `E` position on the left or `I` on the right
  (Colemak `F` or `U`). Copy the matching UF2 to `AM_HATSU`.
- `&bootl` runs on the event source. Keep the direct `0x57` write to
  `NRF_POWER->GPREGRET` before `sys_reboot(SYS_REBOOT_COLD)`. Zephyr 4 no
  longer writes the reboot type there. The retention path is unreliable on
  the right half.
- For J-Link application recovery, **never mass-erase**. It destroys the
  Adafruit UF2 bootloader at `0xf4000`. Keep the MBR at `0x0` intact.
  Convert the UF2 to a binary with application base `0x1000` before using
  `openocd -f interface/jlink.cfg -c "transport select swd; source
  [find target/nrf52.cfg]; init; reset halt; program <firmware>.bin 0x1000 verify reset
  exit"`.
  `bootloader/flash.sh` is for initial bootloader installation and can erase
  the OEM firmware permanently. Do not use it for application recovery.
- For stuck pairing, reset settings on both halves with their respective
  `settings_reset` images, then restore normal firmware. This clears bonds.
  For J-Link settings recovery, erase only the storage partition at `0xd4000`
  (size `0x20000`). See `dts/hatsu.dtsi` for the partition map.
- SWD pads are GND/IO/CLK (+3V on left). See `bootloader/pinout.png`.

## Hatsu boards and indicators

- `boards/angry_miao/hatsu_left/` and `boards/angry_miao/hatsu_right/` contain
  the nRF52840 HWMv2 definitions. Keep the qualified filenames
  `<board>_nrf52840_zmk.dts` and `<board>_nrf52840_zmk_defconfig`.
  The halves use different row and column GPIO orders. Copying one to the
  other mirrors keys. Keep the left transform offsets.
- `dts/hatsu.dtsi` defines the shared matrix transform, USB and boot-magic keys.
  Keep `zmk,physical-layout` as the chosen node. The 52 keys in
  `dts/hatsu_physical_layout.dtsi` use centi-keyunits and centi-degrees.
- Pass the child ordinal (`DT_NODE_CHILD_IDX`) to `drivers/led/aw20216s.c`.
  The `index` property selects the PWM register. Each LED child in
  `led-channels` needs `#led-channel-cells = <0>;`.
- Each half maps 26 backlight LEDs and four RGB indicators to the AW20216S
  over SPI. `drivers/sensor/cw2015/` reads the I2C fuel gauge and wakes it
  during initialization. It does not control charging.
- Keep custom behavior nodes in the keymap overlay. ZMK compiles the keymap
  against a stub devicetree without board nodes. The left central resolves
  bindings, but the right firmware still needs the event-source `bootl` and
  GLOBAL `bat` and `lc` nodes. The right peripheral has no keyboard USB HID output.
- In `config/hatsu_left.keymap`, `layer_N` maps to zero-based index N.
  Keep one RGB24 value per layer in the top-level `zmk,layer-colors` node,
  selected by `chosen { zmk,layer-colors = &layer_colors; }`. Colemak
  (`layer_0`) has no layer color. SYSTEM (`layer_4`, index 4) is blue.
  Keep the table in keymap order. Nested indicator properties can disappear
  under the inherited keymap binding. Preserve the length and nonzero color
  assertions in `src/battery_indicator.c`.
- The hidden GLOBAL behavior `lc` in `src/behaviors/behavior_layer_color.c`
  sends the color of the highest active colored layer in `param1` on layer changes,
  activity changes and peripheral reconnects. Keep it unbound. It carries
  no power state.
- While active, indicator priority from highest to lowest is `&bat`, layer
  color, solid green (≥80%), USB power pulse where available, low battery
  red (<20%), then dark. Inactive indicators are off. Green marks a display
  threshold and does not establish charge completion. `&bl` toggles the
  backlight on SYSTEM.

## Shared battery telemetry

- This revision has no managed Hatsu charger or Qi detection. The charging
  flags infer wired power from `zmk_usb_is_powered()` on the central and
  raw nRF VBUS on the peripheral. Neither measures charge current or confirms
  charge completion. Keep hardware schematics confidential.
- The split peripheral cannot enable `CONFIG_ZMK_USB` through its defconfig.
  `nrf_power_usbregstatus_vbusdet_get()` reads the hardware bit independently
  of the USB stack. Physical VBUS wiring remains unverified. Telemetry adds
  no wake source and does not change sleep policy. A sleeping peripheral
  stops sending. Verify sleep, wake and charging behavior on hardware.
- `src/charge_state.c` reports central wired power through BLE BAS 1.1 Battery
  Level Status (`0x2BED`) under `CONFIG_ZMK_CHARGE_STATE_REPORTING`. Wireless
  power stays unknown. Keep the initial update queued on the low-priority
  workqueue because Zephyr's `bas_init()` clears the field at the same priority.

### USB reports

- `src/usb_battery.c` runs on the central under `CONFIG_ZMK_USB_BATTERY_REPORTING`.
  Register at `CONFIG_ZMK_USB_HID_INIT_PRIORITY` before ZMK enables USB.
  Never modify ZMK's `HID_0` reports or call `usb_enable()` again.
- All three centrals set `CONFIG_USB_HID_DEVICE_COUNT=3`. `HID_1` reports the
  left battery independently of BLE. `HID_2` needs the internal BLE split for
  the right battery. Keep `CONFIG_USB_DEVICE_SN=""` and its build assertion.
  Linux 6.19 derives both battery names from a shared serial and rejects the
  second with `-17`. Changing report IDs cannot fix this. An empty serial
  gives distinct HID paths but can change USB by-id paths and battery history.
  BLE bonds and bootloader identity are unaffected. Verify Studio on hardware.
- Keep report ID 1's percent + 1 encoding (1–101), Charging bit and always-zero
  Consumer Mute byte. Linux needs the input capability to retain the interface.
  The offset keeps older kernels from dropping a true 0% reading.
- Advance the two persistent RAM buffers per interface only on accepted writes
  to protect pending DMA. Avoid semaphores that aborted transfers can strand.
  Report on USB, battery and peer events and every 30 seconds. Never wake
  suspended USB.
- Withhold missing or stale right readings. Linux HID and UPower may cache old
  values. Consumers that need validity must check `available` in vendor feature
  report 2, `[2, available, percent, charging]`.

### Split transport

- All three keymaps include `config/telemetry/split_battery.dtsi`. Both halves
  need matching firmware. Reserve `zmk,input-split` register 254 for the virtual
  source and its dedicated proxy callback. Never attach normal input listeners
  or processors or encode telemetry in standard BAS battery bytes.
- Compile `src/split_battery.c` whenever the devicetree source is enabled.
  `settings_reset` disables BLE but can retain a proxy referencing the source.
  Keep the inert `DEVICE_DT_DEFINE` outside the runtime gate and use
  `CONFIG_KERNEL_INIT_PRIORITY_DEFAULT` to avoid an INPUT-only dependency.
  Runtime telemetry selects `ZMK_POINTING` because upstream nests input-split
  under pointing. This can add pointing capabilities to `HID_0`.
- Keep the hidden `sbat` behavior in CMake and both halves' devicetrees.
  Never bind it to a key. Each split connection gets a fresh challenge.
  Private MSC packets must echo the full token across the code and value
  fields. Reject old-session packets even after reconnect. A BLE host
  disconnect does not imply a split disconnect.
- After the handshake, the peripheral polls raw VBUS and cached state of
  charge every second. It sends changes and 10-second heartbeats. The central
  validates packets and expires the cache after 35 seconds.

## Build and split safeguards

- Keep behavior node names invoked over the split **≤ 8 characters**.
  Longer names can silently fail on peripherals.
- Keep `CONFIG_SETTINGS` enabled on both halves so pairing survives resets.
- Hatsu boards need `select ZMK_BOARD_COMPAT if BOARD_<NAME>_NRF52840_ZMK`.
  Start each board DTS with `/dts-v1/;` and include
  `<common/nordic/nrf52840_uf2_boot_mode.dtsi>`.
- List new module sources under `src/` explicitly in the root `CMakeLists.txt`.
  Missing behavior devices can otherwise fail silently at runtime.
- Guard central-only event subscriptions and `as_*()` accessors with
  `KEYMAP_LOCAL` as in `src/battery_indicator.c`. Layer, endpoint and active
  BLE profile events can break peripheral linking. Activity, battery,
  position and split peripheral status events compile on both halves.
- `SYS_INIT` priorities must be decimal literals or symbols expanding to one.
  Arithmetic produces invalid linker section names and fails at link time.
  Queue work when an update must follow another initializer at the same priority.
