# zmk-config

This branch pins ZMK v0.3 in `config/west.yml`. The shared matrix in
`build.yaml` targets Corneish Zen v2 and Tractyl. Check the path filters in
`.github/workflows/` for the relevant board and shared builds.

## Hatsu reference only

`build-hatsu.yaml` has an empty matrix here. Hatsu needs the newer hardware
model on upstream ZMK main. The notes below describe retained Hatsu sources.
Do not flash Zen or Tractyl artifacts to a Hatsu.

### Hatsu recovery reference

- Normal path (no debugger): SYSTEM + `E` (left) / SYSTEM + `I` (right) → `AM_HATSU`
  drive → copy uf2. This is the custom `&bootl` behavior (writes `0x57` to
  `NRF_POWER->GPREGRET` then `sys_reboot()`).
- J-Link recovery: `openocd -f interface/jlink.cfg -c "transport select swd; source
  [find target/nrf52.cfg]; init; reset halt; program <firmware>.bin 0x1000 verify reset
  exit"` — **never mass-erase** (kills the UF2 bootloader at 0xf4000). Convert uf2→bin
  with the python snippet used in git history (UF2 base 0x1000).
- Settings partition at `0xd4000` size `0x20000` holds bonds; erase it via J-Link or
  flash `settings_reset-*.uf2` to both halves when pairing is stuck.

### Retained Hatsu sources

- `boards/angry_miao/hatsu_{left,right}/` — HWMv2 board defs. dts/defconfig files must be
  named `<board>_nrf52840_zmk.{dts,overlay,defconfig}` (qualifier-suffixed)
- `dts/hatsu.dtsi` — shared: kscan transform, flash partitions, usbd, boot-magic keys
- `dts/hatsu_physical_layout.dtsi` — 52-key layout (centi-keyunits, centi-degrees)
- `drivers/led/aw20216s.c` — LED driver; children ordered = LED numbers, `index` prop =
  PWM register. Callers pass child **ordinal** (`DT_NODE_CHILD_IDX`)
- `drivers/sensor/cw2015/` — read-only fuel gauge. This revision has no managed Hatsu charger.
- `src/` — backlight-map (custom `zmk_backlight_*` impl), battery_indicator, behaviors.
  Battery indicator doubles as the layer RGB display: per-layer colors live in a
  top-level `layer_colors` node in the keymap (`compatible = "zmk,layer-colors"`, one
  uint32 per layer index). With zero-based indices, `layer_N` maps to entry N.
  Here `layer_0` is dark and SYSTEM (4) is blue. Check the current keymap
  before moving layers. The table is selected via `chosen { zmk,layer-colors =
  &layer_colors; }`. Layer state exists only on the central; peripherals receive the
  active color through the `lc` relay behavior (see implementation notes below). Indicator states,
  ascending precedence: dark < low-batt red (unplugged only) < charging pulse < full
  solid green (≥80%) < layer colors < `&bat` bar; there is deliberately no
  BT-profile display
- `config/hatsu_left.keymap` is the single source of truth; `config/hatsu_right.keymap`
  is a git **symlink** to it (T in `git status` = typechange). The build requires a
  file with that exact name per shield, and GLOBAL behaviors (`bootl`, `bat`) must
  exist in the right firmware's devicetree even though the peripheral resolves no
  bindings itself. Never convert back to separate files. Custom behavior nodes live
  in the keymap overlay (ZMK compiles keymaps against a stub dts — board dts nodes
  are NOT visible there)
- Studio is disabled in the retained `config/hatsu_left.conf`.

### Hatsu implementation notes

- **Custom behavior node names must be ≤ 8 characters** or they silently fail to invoke
  on split peripherals (nodes are named `bat`/`bootl` for this reason)
- Zephyr ≥ 4 removed the nRF `sys_reboot(type)` → GPREGRET write; the Zephyr
  retention/bootmode path does not work reliably on the right half. Direct GPREGRET
  write + system reset works on both
- Left and right half row-gpio orders differ (right is NOT a copy of the left; getting
  this wrong mirrors all keys) — keep in sync with the original MiaoBreak dts
- `zmk,physical-layout` (with `keys`) replaces the `zmk,matrix-transform` chosen node
- Boards need `select ZMK_BOARD_COMPAT if BOARD_<NAME>_NRF52840_ZMK` and the
  `uf2_boot_mode.dtsi` include; dts files need `/dts-v1/;`
- phandle-array `led-channels` requires `#led-channel-cells = <0>;` in each LED child
- `CONFIG_SETTINGS` must be on BOTH halves or split pairing is lost on reset
- Right half is the BLE peripheral: no USB HID output, no keymap of its own (central
  resolves; behaviors route by locality)
- Nodes whose compatible matches NO loaded binding lose all non-whitelisted props
  SILENTLY (edtlib treats the node as unbound and skips validation); with a matching
  binding, undeclared props become a hard error instead. Keymap layer children inherit
  the `zmk,keymap` child-binding recursively. Even a dedicated subnode binding
  (`hatsu,layer-indicator` + `compatible` on each `indicator {}`) still dropped props in
  CI for reasons never pinned down — do NOT retry that scheme; use the separate
  `zmk,layer-colors` chosen node (proven to compile green). BUILD_ASSERTs in
  battery_indicator.c (`DT_PROP_BY_IDX != 0`) catch silent drops at compile time
- Module source files are listed EXPLICITLY in the root `CMakeLists.txt` — a new .c
  file that isn't added compiles into NOTHING and fails silently (e.g. a behavior
  device simply never exists; runtime name-lookup invocations just log a warning and
  no-op). When adding sources, always extend the CMakeLists list
- ZMK compiles several events' implementations ONLY into the central build
  (`app/CMakeLists.txt` wraps e.g. `layer_state_changed.c`, `endpoint_changed.c`,
  `ble_active_profile_changed.c` in the `(!SPLIT || ROLE_CENTRAL)` block). Referencing
  their `as_*()` accessors unconditionally breaks the PERIPHERAL link — gate every
  reference with `KEYMAP_LOCAL` (`activity_state_changed`, `battery_state_changed`,
  `position_state_changed`, `split_peripheral_status_changed` compile on both halves)
- Layer colors mirror to the peripheral via the hidden GLOBAL behavior `lc`
  (`src/behaviors/behavior_layer_color.c`, never bound to a key): the central invokes it
  programmatically on layer/activity/peripheral-reconnect events, and
  `zmk_behavior_invoke_binding()` fans GLOBAL invocations out over the split transport
  with param1 carrying the RGB24 color. The relay carries no charging state.

### Hatsu hardware reference

- Per half: AW20216S (SPI) driving 26 white backlight LEDs + 4 RGB LEDs (battery bar),
  CW2015 fuel gauge (I2C), no reset button.
- This revision does not report Qi charging. USB presence alone cannot prove
  charging progress, peripheral wake behavior or overnight charge completion.
  Do not infer physical wiring from firmware flags. Schematics are confidential.
- SWD pads: GND/IO/CLK (+3V on left), photo in `bootloader/pinout.png`
- Backlight: `&bl` on SYSTEM layer; battery bar: `&bat`; see the keymap for bindings
