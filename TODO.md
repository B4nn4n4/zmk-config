# TODO — Hatsu firmware roadmap

## Verify on hardware

- Battery indicator states (priority order): `&bat` green bar > two-second USB or
  Bluetooth profile indication on the left > per-layer colors including blue SYSTEM
  > solid green on external power at ≥80% with the limit off > green USB or cyan Qi pulse
  (outranks low-batt so plugged-in cells show charge progress) > SoC < 20% solid red
  (unplugged only); default layer dark otherwise.
- Mirrored layer colors on right half: toggle num/raise/gaming/system/fusion → both
  halves match (incl. stacked layers); idle-sleep then wake on default layer → BOTH
  dark on battery (peripheral reconnect resend). Each managed half displays
  its own charging state, including during idle.
- Deep sleep: halves sleep, wake on keypress, re-pair cleanly, indicator resumes
- Verify USB and Qi charging under observation on each half. Check right-side
  pin assignments and P0.04 wake, the 80% cutoff and policy sync on reconnect.
  Follow the charging precautions in README.md.

## Done

- [x] Per-layer RGB indication: top-level `layer_colors` node in the keymap
      (`compatible = "zmk,layer-colors"`, one uint32 per layer index, 0 = none) selected
      via `chosen { zmk,layer-colors = &layer_colors; }`. QWERTY has no layer color, NUM is cyan,
      RAISE orange, SYSTEM blue, GAMING mint and FUSION magenta. Replaces old
      upper/lower white patterns and their Kconfig entries. NOTE: an inline-subnode
      scheme (`indicator { color = ...; }` under each layer + dedicated binding) kept
      silently dropping props in CI even with the binding present — chosen-node table is
      the proven path; BUILD_ASSERTs in battery_indicator.c guard against drops
- [x] RGB battery indicator rework: state-based render loop with layer/BLE/battery/USB/
      activity event listeners; pink default removed; `&bat` bar now green; gentle idle
      sweep animation; layer 2 = white `[on on off off]`, layer 3 = white `[off off on on]`
- [x] Layers: `upper`(2) + `lower`(3) inserted (all `&trans`), 2 `reserved` layers added;
      `system` moved to index 4 (fixed missing thumb row: 48 → 52 bindings)
- [x] Deep sleep: `CONFIG_ZMK_SLEEP=y` + `wakeup-source` on both kscan nodes
- [x] Managed Hatsu charge indication uses the SGM41511 phase for USB and Qi.
      The bar also pulses during Qi startup checks and goes dark at the 80% cutoff.
- [x] Board port to upstream ZMK (Zephyr 4.1, HWMv2)
- [x] AW20216S + CW2015 out-of-tree drivers
- [x] ZMK Studio (physical layout with rotated thumbs)
- [x] `&bootl` disassembly-free UF2 flashing on both halves
- [x] Persistent split pairing (settings on both halves)
- [x] settings_reset images in CI
- [x] Per-half bootloaders (`AM_HATSU_L`/`AM_HATSU_R`) at ashleymcdonald/Adafruit_nRF52_Bootloader
