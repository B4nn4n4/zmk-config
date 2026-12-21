# zmk-config (unified)

Hatsu, Corneish Zen v2 and Tractyl (nice_nano + tracktyl shields) share a single **QWERTY** base layout. This config targets **upstream ZMK main** (Zephyr 4.1).

## Boards

| Board | Build target | Keymap | Conf |
|-------|--------------|--------|------|
| Hatsu | `hatsu_left//zmk`, `hatsu_right//zmk` | `config/hatsu_left.keymap` (symlink `hatsu_right`) | `hatsu_left.conf` / `hatsu_right.conf` |
| Zen v2 | `corneish_zen_left//zmk`, `corneish_zen_right//zmk` | `config/corneish_zen.keymap` | `corneish_zen.conf` |
| Tractyl | `nice_nano//zmk + tracktyl_left/right` | `config/tracktyl.keymap` (symlinks) | `tracktyl*.conf` + `config/boards/shields/tracktyl/` |

## Shared layouts

- `config/layouts/alphas.h` — shared QWERTY letter macros (`QW_R*`). Each board positions the keys for its own geometry.
- `config/behaviors/homerow.dtsi` — shared 200 ms balanced hold-taps for home row modifiers.
- `config/combos/umlauts.dtsi` — ä/ö/ü/ß combos for all three boards, parameterized by three `UML_ROW*` origin macros each keymap defines (so positions are computed, not hand-listed per board).
- `config/west.yml` — `zmk@main` + `zmk-pmw3610-driver@main` for Tractyl trackball.

### Layers

- All boards boot into `0 BASE_QWERTY` and share `1 LOWER/NUM`, `2 RAISE/NAV` and `3 SYSTEM`. Hatsu leaves the base layer dark so battery and charging indications remain visible.
- Hatsu and Zen have `4 GAMING` and `5 FUSION`. On FUSION, tap A for A or hold for Shift. The spare thumb positions (Hatsu 50 and Zen 37) are unbound on QWERTY and FUSION.
- Tractyl has `4 MOUSE`, `5 GAMING` and `6 FUSION`. On FUSION, tap A for A or hold for middle click.
- On Zen, hold thumb 41 for SYSTEM on QWERTY.
- To return to QWERTY from FUSION, press thumb 41 on Hatsu or Zen. GAMING uses thumb 50 on Hatsu and 40 on Zen. On Tractyl, chord Space + Enter within 50 ms to exit either mode.
- Hatsu Studio starts locked. Hold SYSTEM and press position 5 (left innermost top key, T on QWERTY) to unlock. If Studio has saved an older keymap, restore the firmware bindings from a trusted configuration before relying on the new keys.

All boards keep F-keys and numbers on NUM, arrows and media keys on NAV, and Bluetooth controls on SYSTEM.

### Umlauts (all boards)

`X` is the anchor, the other key is the vowel: **X+A = ä, X+O = ö, X+U = ü, X+Z = ß** (`Z` for the "sz" transliteration — QWERTY's `S` shares the ring finger with `X` and can't be chorded). Hold either shift for Ä/Ö/Ü.

Set the host layout to **US, international with AltGr dead keys**. The four combos send `RA(Q)/RA(P)/RA(Y)/RA(S)` on QWERTY and FUSION only.

### Trackball scrolling (Tractyl)

Hold **LOWER** for vertical, **RAISE** for horizontal. Reachable three ways: the thumbs, the scroll combo (`combo_middleclick`, hold = LOWER) with the right thumb added for horizontal, and the ball-activated `MOUSE` layer, whose Space/Bksp thumbs (pos 30/31) are now layer-taps for the same purpose.

`scroll_h` is declared **before** `scroll_v` in `trackball_listener` deliberately: ZMK evaluates listener overrides top-to-bottom and the first match wins (later overrides *and* the parent's base processors are skipped), so with both layers held RAISE takes precedence and a vertical scroll becomes horizontal.

## Keymap overview

> Interactive version (rendered HTML): [`keymap_overview.html`](https://b4nn4n4.github.io/zmk-config/keymap_overview.html) via GitHub Pages.
> GitHub strips `<script>`/`<style>` from READMEs, so the layer graphics below are embedded SVGs generated from the same data (thumb clusters sit under their respective half).
> Legend: `·` = no key, `▽` = transparent (fall through to lower layer), `KEY (hold)` = tap KEY / hold MOD or layer, `mo` / `tog` / `TO` = momentary / toggle / jump-to layer.

<!-- KEYMAP-OVERVIEW-START -->

### Hatsu · 52 keys
Source: `config/hatsu_left.keymap (symlinked as hatsu_right.keymap) · 52 keys (pos 0–51) · 6 layers · 7 combos`

**Combos (Hatsu · 52 keys)** — 50 ms timeout unless noted

| Name | Keys (pos) | Output | Note |
|---|---|---|---|
| `combo_esc` | 0 + 1 | `ESC` | top-left two keys |
| `combo_bootload` | 44 + 47 | `&bootl (UF2)` | hidden thumb chord (both ∅ on QWERTY) |
| `combo_sysreset` | 45 + 46 | `&sys_reset` | hidden thumb chord (both ∅ on QWERTY) |
| `combo_ae` | 26 + 13 | `ä — &kp RA(Q)` | X + A · QWERTY + FUSION · **40 ms** ("ax" is a real bigram) |
| `combo_ss` | 26 + 25 | `ß — &kp RA(S)` | X + Z · QWERTY + FUSION · Z not S ("sz"); QWERTY S shares the ring finger with X |
| `combo_oe_qw` | 26 + 9 | `ö — &kp RA(P)` | X + O · QWERTY + FUSION |
| `combo_ue_qw` | 26 + 7 | `ü — &kp RA(Y)` | X + U · QWERTY + FUSION |

![Layer overview — Hatsu · 52 keys](docs/keymap-hatsu.svg)

### Corneish Zen · 42 keys
Source: `config/corneish_zen.keymap · 42 keys (pos 0–41: 3×12 + 6 thumbs) · 6 layers · 7 combos`

**Combos (Corneish Zen · 42 keys)** — 50 ms timeout unless noted

| Name | Keys (pos) | Output | Note |
|---|---|---|---|
| `combo_esc` | 1 + 2 | `ESC` | Q + W |
| `combo_bootload` | 0 + 11 | `&bootloader` | outer top-row ∅ pair |
| `combo_sysreset` | 12 + 23 | `&sys_reset` | outer homerow ∅ pair |
| `combo_ae` | 26 + 13 | `ä — &kp RA(Q)` | X + A · QWERTY + FUSION · **40 ms** ("ax" is a real bigram) |
| `combo_ss` | 26 + 25 | `ß — &kp RA(S)` | X + Z · QWERTY + FUSION · Z not S ("sz"); QWERTY S shares the ring finger with X |
| `combo_oe_qw` | 26 + 9 | `ö — &kp RA(P)` | X + O · QWERTY + FUSION |
| `combo_ue_qw` | 26 + 7 | `ü — &kp RA(Y)` | X + U · QWERTY + FUSION |

![Layer overview — Corneish Zen · 42 keys](docs/keymap-zen.svg)

### Tractyl · 33 keys
Source: `config/tracktyl.keymap + shields/tracktyl/tracktyl.dtsi transform (3×10 + 3 thumbs) · 33 keys (pos 0–32) · 7 layers · 10 combos`

**Combos (Tractyl · 33 keys)** — 50 ms timeout unless noted

Only the exit chord runs on GAMING. Bootloader and reset chords run only on QWERTY.
Escape also runs on FUSION. Both middle-click chords run on QWERTY, MOUSE and FUSION.

| Name | Keys (pos) | Output | Note |
|---|---|---|---|
| `combo_esc` | 0 + 1 | `ESC` | Q + W |
| `combo_middleclick` | 12 + 13 | `&mlt LOWER MCLK (tap MCLK / hold LOWER)` | **scroll combo** — holding it puts the trackball in vertical scroll |
| `combo_middlepress` | 16 + 17 | `&mkp MCLK` | J + K |
| `combo_bootload` | 0 + 30 | `&bootloader` | Q + LOWER/Space thumb |
| `combo_sysreset` | 0 + 24 | `&sys_reset` | Q + B |
| `combo_exit_mode` | 30 + 32 | `&to BASE_QWERTY` | Space + Enter on GAMING or FUSION |
| `combo_ae` | 21 + 10 | `ä — &kp RA(Q)` | X + A · QWERTY + FUSION · **40 ms** ("ax" is a real bigram) |
| `combo_ss` | 21 + 20 | `ß — &kp RA(S)` | X + Z · QWERTY + FUSION · Z not S ("sz"); QWERTY S shares the ring finger with X |
| `combo_oe_qw` | 21 + 8 | `ö — &kp RA(P)` | X + O · QWERTY + FUSION |
| `combo_ue_qw` | 21 + 6 | `ü — &kp RA(Y)` | X + U · QWERTY + FUSION |

![Layer overview — Tractyl · 33 keys](docs/keymap-tractyl.svg)


<!-- KEYMAP-OVERVIEW-END -->

## Charging state on the host (Waybar)

All three boards report USB charge state to the BLE host. Plain BAS (`0x2A19`) carries
a battery *level* only, so this uses the BAS 1.1 **Battery Level Status**
characteristic (`0x2BED`), which has a charge-state field. Zephyr implements the
characteristic. The standard Hatsu left build uses the SGM41511 charging phase.
Other centrals infer charging from USB power. Enable reporting per central with

```
CONFIG_ZMK_CHARGE_STATE_REPORTING=y
```

in `config/hatsu_left.conf`, `config/tracktyl_left.conf`, `config/corneish_zen_left.conf`.

Host side, `host/waybar-zmk-charging.sh` reads `0x2BED` over D-Bus (BlueZ's battery
plugin only reads `0x2A19` and `org.bluez.Battery1` has no charging property — the
per-component battery objects that do are still behind BlueZ's experimental D-Bus
flag):

```jsonc
"custom/keeb-charging": {
  "exec": "~/Repos/zmk-config/host/waybar-zmk-charging.sh hatsu",
  "return-type": "json",
  "interval": 30
}
```

The module hides when charging stops. Set `ZMK_SHOW_IDLE=1` to keep it visible.
The `plugged` class means USB power is present and charging is inactive, as
at the Hatsu 80% cutoff. The other classes are `charging`, `discharging` and `absent`.
If several devices match, the first charging device wins. Otherwise the module
shows the first readable device's battery state.

### Hatsu Bluetooth voltage and charger diagnostics

The normal left Studio image and the left debug images enable
`CONFIG_HATSU_BLE_VOLTAGE_DEBUG`. Only the debug images replace Studio
with USB logging. The basic `hatsu-left-debug.uf2` image reads the charger
without managing it.
Flash the left half, connect it over Bluetooth,
and run `host/hatsu-voltage.sh` on Linux with BlueZ, busctl and jq. Use
`watch -n 10 host/hatsu-voltage.sh` for repeated readings with USB disconnected.
The right half needs no update. USB debug logging replaces Studio and can
include key activity. Restore the normal left firmware after testing.

The left CW2015 is sampled every 10 seconds while awake, including idle.
An encrypted read of characteristic `319219d2-ce0e-4ef0-9b1e-c2f31e8986be`
in service `def6a0d9-d801-467c-babd-064fe8c8995b` returns an unsigned 16-bit
little-endian millivolt value. Reads fail before the first sample, after a
sensor error or when the sample is at least 20 seconds old. Voltage alone
cannot measure charge current or detect Qi. Standard BAS reporting is unchanged.

Run `host/hatsu-voltage.sh --charger` to read the left SGM41511 on the same
schedule. The phase reports what the charger is doing. The current and voltage
settings are programmed limits, not measurements. The input class reflects
the PSEL pin and cannot distinguish a USB cable from a Qi receiver. A charge
enable setting of 1 still requires the hardware enable pin and other charging
conditions. The active limiting flags describe only the sampled instant.

Encrypted characteristic `ec27a97a-0b27-4dee-897b-9162841f97b9` returns 12
bytes in order: result, REG0B, REG08, REG0A, then REG00 through REG07.
Only result 1 has a complete sample. Result 2 means the ID read failed,
3 means an unexpected part, and 4 means a later read failed. Charger errors
leave voltage reporting available. The firmware checks the part at I2C
address `0x6B` first. Routine diagnostics never write charger settings. Periodic sampling
skips the latched fault register REG09.

On the basic left debug image only, run `host/hatsu-voltage.sh --faults`
to **consume and save the fault history**.
The first encrypted read of `4399354c-c656-4491-aa48-6ab6b8f9de77` requests
two consecutive single-byte REG09 reads on the workqueue. The first captures
history since the last read or charger reset. The second captures active faults.
The NTC bits reflect the temperature input at each read. Both bytes are cached
in RAM until reboot. Repeating the command shows that same snapshot. Save it
before rebooting. See the [SGM41511 register map](https://www.sg-micro.com/product/SGM41511).

The three response bytes are state, history, and active faults. State 1 means
pending, 2 complete, 3 identification failed, 4 history read failed, and
5 only history is valid. Failed I2C transfers are never retried automatically.
A set `WATCHDOG_FAULT` bit is expected in standalone mode. Check the separate
charge fault field for a charging safety timer expiry.

### Supervised left USB charging

The standard left Studio image and the two left charge debug images
support the original 3.8 V, 5000 mAh pack
rated for 4.35 V. All three require an enumerated USB data connection. Use an
encrypted Bluetooth connection for the commands below.
Keep Qi disconnected. Never connect or remove the pack with external power
present. Keep the keyboard under observation throughout the test. Unplug
USB immediately if charging resumes unexpectedly or the pack gets hot.

The [SGM41511](https://www.sg-micro.com/product/SGM41511) needs both
CHG_CONFIG and a low nCE. This build pulls P1.09 up at startup and only
sinks it under an interrupt timer. Wiring is inferred from stock R1.00.26
and the earlier pulse. A reset or bootloader can release the pin before
the application starts. This is not a hardware interlock. Voltage alone
cannot prove that a pack is installed.

#### Automatic USB start

Both standard Hatsu images and `hatsu-left-auto-charge-debug.uf2`
enable `CONFIG_HATSU_USB_AUTO_CHARGE`.
Wake each half on battery alone and allow a few seconds for the
`armed` state. The controller checks for no charger input and a voltage
from 3.100 V to below 4.108 V. A boot with USB attached shows `replug`.
Disconnect USB, let the board run on battery, then reconnect.

After USB enumeration the controller waits two seconds, performs the
one-second 60 mA probe and the 55-second stop check, then starts charging
at the limits below. No Bluetooth connection or start command is needed.
`host/hatsu-voltage.sh --control` reports progress. Use `--stop` to end
the session. A stop, USB suspend/reset or normal completion leaves
charging off until a fresh battery-to-USB transition. A fault locks out
further starts even after replugging. Disconnect power and investigate.
The six-hour session limit can stop charging before this pack is full.

#### Manual start

Use `hatsu-left-charge-debug.uf2` for the manual sequence.

1. Read `host/hatsu-voltage.sh --control`. Expect idle, P1.09 high,
   valid telemetry, REG01 0A, a plausible cell reading and REG08 phase off.
2. With the battery installed, `--verify-stop` requests a one-second
   60 mA test with 100 mA input. The controller must see active charging
   followed by 55 seconds off with the pin high and CHG_CONFIG still set.
   It then clears CHG_CONFIG. Wait for `ready`.
3. Only `--charge` from ready requests sustained charging. It uses a 400 mA
   input limit within a 500 mA USB request, 300 mA fast charge, 60 mA
   precharge and termination, and the default 4.208 V target. These are
   settings. Neither the gauge nor this control reports measured current.
   The 40-second watchdog is serviced every eight seconds. Thermal protection,
   termination and the six-hour safety timer stay enabled.
4. `--stop` releases the pin immediately and queues software inhibit.
   Observe `--control` until done after 55 seconds off. Bluetooth disconnect,
   loss of configured USB, termination or failed checks also end the session.
   A stall releases the pin after at most 2.5 seconds if interrupts still run.
   No automatic restart. Investigate any locked state with power removed.

The encrypted control UUID is `122b16e4-2904-40d1-973e-ab0d508967fd`.
Reading it never starts a test. The controller reserves REG09 for start
checks and fault diagnosis. Periodic samples and watchdog service skip
REG09, and the separate `--faults` command is unavailable.
The control snapshot reports the captured REG09 history and current values,
or marks any unavailable bytes. Capture validity is unknown on older firmware.
Use the matching host reader with new firmware. Older readers include the
capture flags in the displayed probe value.
The left LED, USB charging bit and BLE charge state use the charger phase in
both modes. Reset images omit the charger controller.

### Automatic Hatsu Qi charging

Both standard Hatsu images enable `CONFIG_HATSU_QI_AUTO_CHARGE`
and `CONFIG_HATSU_QI_WAKE`. Let each half reach `armed` on battery
alone before setting it on the pad. Leave USB disconnected. The receiver
supplied power on the tested left half with P1.00 untouched. Both wired indicators were
low and the SGM41511 reported good input power. This combination selects Qi.

The right peripheral runs its own controller, including the gate timer,
charger identification, register checks and cell voltage limits. It can
charge without the left. The right pin assignments are inferred from the
stock firmware and have not been verified electrically. P1.09 controls
the gate, P0.05 checks for a cable and P0.04 senses the charger interrupt.
The Bluetooth diagnostic commands, including `--stop`, target the left
only. To stop the right, remove its USB cable and lift it off the pad.

The controller runs the same two-second settling delay, 60 mA probe,
55-second stop check and 300 mA charge profile as USB. Bluetooth is optional.
Use `host/hatsu-voltage.sh --control` to check `Qi-auto=1` (enabled),
`Qi-source=1` (selected) and the phase. Bit 3 of the extra status byte
selects automatic operation. The encrypted control accepts `--stop` and
charge limit settings. Neither can start a session.

Lifting the board or connecting USB stops the Qi session. While valid Qi
power is present, each managed half defers inactivity poweroff during
the probe, stop check, charge and solid green indication. Normal idle and
Studio locking still run. The controller renews the sleep guard on each
healthy poll. The guard normally expires within 2.5 seconds. After pad
removal it allows up to 5.5 seconds for the battery checks to finish.
The battery sleep timeout remains one hour from the last activity.
The six-hour charge limit and the emergency gate release on sleep
are unchanged. After a stop,
completion or unqualified reset on the pad, lift the board and let it run on battery
for about five seconds before replacing it. The controller checks four
consecutive battery samples after receiver loss to reject brief dropouts.
If power falls between register reads, `qi-loss` means the gate is already
off. The next poll must confirm battery-only operation within one second.
Persistent input, an inconsistent reading or a charger fault locks charging.
Keep the board under observation. Remove it immediately if it heats up,
swells or smells unusual. A `locked` state requires investigation off power.

Run `host/hatsu-voltage.sh --control` over Bluetooth. Bit 7 in the source
byte indicates that bits 4–6 report `Qi-awake`, `idle` and `green80`.
The first flag is the Qi sleep guard. It can be set while the keyboard is idle.

### Waking from System OFF

When armed on battery, each half enables low-level SENSE on P0.04
alongside the normal key wake sources. The charger can pulse this line for
several reasons. A single-use marker in GPREGRET2, a System OFF reset and
the P0.04 latch qualify a wake for the first receiver check. The controller
still checks both wired signals, the receiver, gate and cell before starting
the usual probe. An ordinary reset on a powered pad cannot skip these checks.

On the left, use `host/hatsu-voltage.sh --wake` over Bluetooth to check `eligible=1`
on battery. After placement, `reset=0x00010000 marker=1 latch04=1` shows
the charger interrupt was latched across System OFF. If Qi power is already
good at the first check, `accepted=1` indicates the controller used the
pre-sleep battery check. The interrupt can also arrive before steady power.
In that case `accepted=0` is expected. The board arms again on battery
and starts the probe when power arrives. The cyan pulse starts with the
Qi checks and may require centering the board. Use `--control` to confirm
the `charging` phase.

Only the manual `hatsu-left-qi-wake` diagnostic image accepts the encrypted
`--sleep-test` command once per boot while eligible. For 90 seconds it
shortens the inactivity timeout to 30 seconds from the last input, so an
idle board may sleep immediately. This override clears on reset.

### Hatsu RGB charging indicator

On each managed half, the bar pulses cyan throughout the Qi startup
check and charging, including idle. On USB it pulses green during active charging.
Even at 0% one LED pulses. With the limit off, all four turn solid green
at 80% for the rest of that connection. Charging can continue while green.
With the limit on, the bar goes dark at the cutoff. Check the charger
phase or BLE charging flag for actual charging activity.
On battery, the default layer stays dark except for a red warning below
20% while active. Layer colors override charging and low-battery signals
at 35% brightness by default.

The left half shows output changes for two seconds over the layer color.
Switching to USB lights all four LEDs green. Bluetooth profiles 0–3 use one
LED each. Profile 4 uses both outer LEDs. They pulse blue when connected,
pulse white when bonded and disconnected, and stay red when unpaired.
Reconnecting the same Bluetooth profile without switching outputs does
not restart the signal. The battery key takes priority over all of these.
If the split link drops, the right half clears the mirrored color and
resumes its own battery or charging indication.

### Optional 80% limit for Hatsu

Both standard images default to charging past 80%. Set
`CONFIG_HATSU_CHARGE_LIMIT_80=y` in both standard builds' CMake
arguments to opt in at build time. For a runtime override, use encrypted
Bluetooth with the paired left half. The setting persists across reboots.

Flash both updated halves for policy synchronization. The left sends the
saved override after the right answers the split session challenge, on
changes and every 30 seconds while connected. The right saves changes
locally and keeps its last policy while disconnected. Each half uses its
own build default when the override is cleared. The host command confirms
the left write only. An older left cannot send the override to the right.
If a write fails, the left continues to send its last saved policy. If it
cannot read the saved policy at boot, it waits for a successful save before
sending an override.

```sh
host/hatsu-voltage.sh --limit-80 on
host/hatsu-voltage.sh --limit-80 off
host/hatsu-voltage.sh --limit-80 default
host/hatsu-voltage.sh --control
```

Choose one setting. `default` restores the firmware policy. `--control`
shows the effective `limit80`, saved `policy`, build `default`, pending
write, storage error and whether this session stopped at the limit (`capped`).
The controller applies a change after the flash write succeeds. A limit
stop applies to both USB and Qi and requires a fresh battery-to-power
transition to charge again, even if the limit is then disabled.

At cutoff the controller turns off the bar and verifies that charging
stays off for 55 seconds. On Qi it then lets the sleep guard expire.
The usual one-hour inactivity timer keeps counting from the last input.
If it already elapsed, the keyboard can sleep while still on the pad.
USB retains ZMK's normal wired power policy.

The indicator and cutoff use fresh CW2015 voltage samples with
[ZMK's lithium voltage estimate](https://github.com/zmkfirmware/zmk/blob/main/app/src/battery.c).
The first reading at 80% is 4.043 V. Charging can raise the terminal voltage,
so the rested percentage can be much lower. The host can also show an older
reading because ZMK pauses its battery timer at idle. This optional cutoff
does not replace charger safety limits or measure true cell capacity.

### Left Qi input diagnostic

The manual **Build Hatsu Debug** workflow includes `hatsu-left-qi-pins.uf2`.
It retains Studio and the automatic left charging policy. Only this image
observes P0.04 and P0.25, the inputs used by the stock charge manager.
The pins have no internal pull. Both-edge interrupts run for 20 minutes
from boot, then release the inputs. A read error in the interrupt or
2,048 callbacks on either input stops capture early. No wake source is added.

On the paired Linux host, run `host/hatsu-qi-capture.sh` within that window.
The script only reads Bluetooth. Begin on USB, off the pad. Disconnect USB,
wait 10 seconds on battery, center the left on Qi for 10 seconds, then lift
it and leave it on battery. Keep the pack under observation. Remove power
immediately if you notice heat, swelling or an unusual smell. The script
exits after the controller rearms and the Qi sleep guard clears. A reader
error or timeout does not stop automatic charging.

`host/hatsu-voltage.sh --pins` gives one live sample. The encrypted charger
read keeps the 12 cached charger bytes and appends 10 live bytes. These are
`Q`, flags (bits 0 and 1 for the levels, 2 running, 3 error, 4 noise limit),
then two little-endian pairs of 16-bit values in P0.04, P0.25 order.
Each pair reports the callback count and the last completed low interval
in microseconds, capped at 65535. Counts can miss very short pulses.
Timing includes interrupt latency. Compare the first transitions on placement
with the later probe and removal. A change during the probe alone does not
establish that a pin can wake the board on placement.

### Supervised left Qi test

Only the manual debug workflow builds `hatsu-left-qi-test.uf2`. This image
keeps Studio and automatic USB charging. It leaves the receiver control
P1.00 untouched. Stock R1.00.26 reads P0.05 in its USB interrupt handler.
The test observes that pin as an input and also checks nRF VBUS and the
SGM41511 power flags. These signals cannot identify a pad by themselves.

Use the original, intact battery and a known working pad. Stay nearby.
Never use USB and Qi together. Remove the keyboard from the pad immediately
if you notice heat, swelling, unusual smells or unexpected charging.

1. Check `host/hatsu-voltage.sh --control` on USB. Confirm VBUS and P0.05
   are both high. Unplug USB and wait for `armed` with both readings low.
2. Place the left half on the pad. Check for `qi-present`, both wired
   signals low, P1.09 high, valid cell voltage, and power good with
   `--charger`. Stop if any check fails. The test image appends one byte
   to the 20-byte control value (bits 0–2 are VBUS, P0.05 and Qi selection).
3. Only then send `host/hatsu-voltage.sh --qi-test` once. The encrypted
   request runs the same 60 mA probe, 55-second inhibit check and 300 mA
   charge profile as USB. Sustained charging stops after about 117 seconds.
   The gate timer can release the pin independently within 2.5 seconds.
4. Monitor `--control` through the stop. `--stop`, Bluetooth disconnect,
   sleep and wired power detection release the gate. Pad removal is polled.
   Confirm the charger is inactive with P1.09 high before removing the pad.
   A new test requires a fresh battery-only sample and another command.

### Left P1.09 experiment (retired)

**Do not flash the retired P1.09 image from cddec89.** Releasing the pin to
high impedance failed to stop charging, and charging resumed after the
zero-current fallback. The host reader retains `--p109` for read-only
inspection of a cached result on an older image.

### BLE split battery telemetry (right half)

All three central halves also enable `src/ble_split_battery.c` with:

```conf
CONFIG_ZMK_BLE_SPLIT_BATTERY_REPORTING=y
```

This exposes the peripheral (right) half's cached split battery state from
`src/split_battery.c` over an encrypted read+notify BLE GATT characteristic on
the central half:

- Service UUID: `60f554b9-ec21-443a-b22f-2eb6d9b88d27`
- Characteristic UUID: `f22910da-805a-4335-88bc-e3053bb77382`
- Payload (4 bytes): `version(1) available(0|1) level(0..100) charge_flags(0|1|3)`

Bit 0 means charging and bit 1 means Qi. Test bit 0 to detect either source.
With matching managed Hatsu firmware, 0 means idle, 1 means USB charging,
and 3 means active Qi charging. Zen, Tractyl and unmanaged Hatsu peripherals
infer bit 0 from VBUS and never set bit 1. USB HID reports remain unchanged.

The private split tag is `0xA2` for active Qi and `0xA1` otherwise. Flash both
halves together. Older centrals and builds without `CONFIG_HATSU_QI_AUTO_CHARGE`
reject Qi packets. Older managed peripherals report 1 for either charging source.

When the right half has not reported yet, disconnects, or exceeds the 35-second
staleness timeout, `available` is `0` and `level`/`charge_flags` are `0` (never
fabricated as `0%` discharging). Notifications push on state changes, disconnect,
staleness, and initial subscription, while deduplicating unchanged heartbeats.
`settings_reset` and peripheral builds omit this service automatically.

### USB battery reporting

All three central halves also enable `src/usb_battery.c` with:

```conf
CONFIG_ZMK_USB_BATTERY_REPORTING=y
CONFIG_USB_HID_DEVICE_COUNT=3
CONFIG_USB_DEVICE_SN=""
```

This adds **HID_1 for the left/central battery** and **HID_2 for the right/peripheral
battery**. Both expose their own percentage and charging state through
the central's USB data connection. Each has separate endpoint buffers and battery
reports, so older Linux kernels do not merge the two batteries into one device.
ZMK still owns **HID_0**, and Studio's USB serial interface remains separate. The
central battery's USB reporting is independent of BLE and
`CONFIG_ZMK_CHARGE_STATE_REPORTING`; the right battery needs the internal BLE split
connection. Hatsu Right uses the USB device stack for host configuration
and suspend detection. Keyboard HID output remains on the central.

**The application USB serial string is intentionally empty on these centrals.**
Linux 6.19 derives a HID battery's name from the USB serial when present. All
interfaces share that serial, so the second battery otherwise fails registration
with `-17` (`EEXIST`). With an empty serial, Linux falls back to the distinct HID
device names. Changing report IDs alone does not fix that kernel's naming rule.
A compile-time guard rejects a nonempty USB serial with three HID instances.

This changes the USB identity of all application interfaces, including Studio and
logging CDC ports. Serial-based udev rules and `/dev/serial/by-id` paths may change
or disappear. HID battery names and UPower history identifiers can change on
reconnect. Keyboard/product names remain unchanged, so both battery entries may
still have the same human-readable name. Test Studio discovery after reflashing.
BLE identity/bonds and the separate UF2 bootloader's USB identity are not changed.
For the serial-string fix alone, only the central needs reflashing if the
peripheral already runs the split-telemetry firmware.

**For the initial split-telemetry installation, flash both halves.** All three
shared keymaps include
`config/telemetry/split_battery.dtsi`. This opts both roles into
`CONFIG_ZMK_SPLIT_BATTERY_TELEMETRY`: a virtual input source and dedicated
`zmk,input-split` channel at register 254. It has no normal input listener or input
processors, so telemetry cannot generate key presses or pointer movement. Hatsu
and Zen compile ZMK's `input_split.c` directly with Zephyr input enabled. This
keeps battery reporting independent of `ZMK_POINTING`. Tractyl uses ZMK's
normal pointing build for both the trackball and telemetry. Existing trackball channels
and the stock split battery/BLE BAS values are not repurposed. A hidden `sbat`
behavior carries a new central challenge on each split connection; the peripheral
must echo that session token in every telemetry packet. Old queued packets cannot
restore availability after reconnect. The challenge is retried while waiting for
telemetry, including while split discovery/subscription is still starting.
On Hatsu, the first valid reply after reconnect also triggers a layer-color resend.
The peripheral drops its session at disconnect.

On Tractyl, ZMK's pointing activity listener counts every input event. CMake applies
`src/split_battery_activity.h` only to ZMK's `activity.c` to skip the private
source on the peripheral and its proxy on the central. Other input still resets
the idle clock. If upstream changes the registration, the build stops for review.

`src/split_battery.c` polls once a second. It relays changed state and a
ten-second heartbeat with the cached ZMK battery percentage. Managed Hatsu
Right uses the local SGM41511 charging phase for USB and Qi. Other peripherals
use raw nRF52840 VBUS, which requires hardware verification and can only
indicate wired power. Neither source measures current.

Reset images disable BLE but can retain the keymap's telemetry DT nodes. Their
input-split proxy still needs the virtual source device. CMake therefore includes
`src/split_battery.c` based on DT presence; only its telemetry runtime is gated by
`CONFIG_ZMK_SPLIT_BATTERY_TELEMETRY`. The inert device remains defined without
starting telemetry work or pulling BLE dependencies into a reset build.

The numbered Input report is four bytes: `01 (percentage+1) charging 00`. Battery
Strength (usage page `0x06`, usage `0x20`) is the first payload byte, logical range
1–101. Linux scales this exactly back to 0–100%, avoiding older kernels' rejection
of raw-zero interrupt capacity updates. The vendor Feature below uses plain percent;
Charging (page `0x85`, usage `0x44`) occupies bit 0 of the next byte. The final byte
is an always-released Consumer Mute bit with padding. This gives Linux an ordinary
input capability so it does not discard a battery-only interface; it never sends
a Mute press. `GET_REPORT` returns a fresh snapshot of ZMK's cached battery level
and the board's charging flag. Interrupt reports run on battery/USB events and every 30
seconds while configured, with one-second retries on write errors. Suspended USB
is not woken for telemetry; resume/reconnect restarts reports.

Both interfaces also expose vendor Feature report **2** as
`02 available percentage charging`. `available=0` means the remaining fields are
not measurements. Before receiving a right sample, after its split disconnect,
or after 35 seconds without telemetry, the firmware withholds right Input reports
and fails right Input `GET_REPORT` with `-ENODATA`; it never fabricates a 0% or
"discharging" reading for missing data. Reconnection alone does not restore
validity. A new sample is required. Percentage is ZMK's cached gauge reading, not
a guarantee of a fresh sensor conversion; ZMK starts at 0% before its first sample
and can pause gauge updates during idle.

On **Linux 6.3+**, generic HID supports these usages as a device-scoped
`power_supply` battery with percentage and Charging/Discharging status. UPower can
consume that battery without a custom GATT reader. Linux **6.17+** also notifies
charging-state changes immediately; older kernels can need polling. The offset
capacity encoding also makes a genuine empty battery visible on older kernels.
Interrupt delivery requires an opened input/hidraw device, normally supplied by
the desktop input stack; headless hosts may need a reader holding it open. macOS
and Windows battery UI support is not established. This is not a UPS interface.

**Generic Linux HID/UPower can retain the last right-half reading after a split
disconnect.** Suppressing reports cannot invalidate that host cache, and the two
USB battery interfaces remain enumerated while the left USB cable is connected.
Native desktop entries are therefore not proof that the right half is still
connected or charging. Consumers needing strict freshness must read Feature 2's
validity; native UPower does not consume that vendor field. Both entries may use
the same keyboard product name; distinguish them by their USB/HID interface path,
not by a persistent USB serial.

The existing `host/waybar-zmk-charging.sh` remains **BLE-only**. For USB, use the
kernel battery/UPower path. After building and flashing **both halves**, keep the
internal split connected and disable only the host's Bluetooth connection:

```sh
for battery in /sys/class/power_supply/hid-*-battery; do
    [ -d "$battery" ] || continue
    printf '%s\n' "$battery"
    cat "$battery/capacity" "$battery/status" "$battery/scope"
done
upower --enumerate
```

Find two distinct keyboard device batteries, then inspect their UPower paths with
`upower --show-info <path>`. Check kernel logs for absence of duplicate-name/`-17`
registration errors. Verify both battery readings even if both HID interfaces
enumerate. On Zen and Tractyl, the left charging flag follows the USB
data cable, and connecting or disconnecting the right charging cable changes
only the right flag. Verify that each half reports its own percentage. On managed
Hatsu, each flag follows that half's active charger phase. A plugged-in half may
report inactive during preflight, after a stop or when the cell is full. Check
typing on all boards, Studio on Hatsu and the trackball on Tractyl. Verify that only
Tractyl advertises a mouse. Check suspend/resume, unplug/replug, and split
disconnect/reconnect. Inspect Feature 2 when testing missing/stale right data, not
just a cached desktop value. Feature reads need permitted access to the selected
hidraw devices; if that access is denied, underlying telemetry remains unverified.
The serial-string change fixes registration, not a separate 0%/unknown reading.
Compare plain-percent Feature 2 values with kernel/UPower values before changing
gauge sampling or interpreting 0% as a measured empty battery.

Both USB batteries **disappear when the left data cable is unplugged**; they cannot
report over a removed USB link. BLE reporting is still needed for wireless host
status, and its existing charging characteristic still describes the central only.
At 100%, UPower may display FullyCharged even while a VBUS-based flag remains set.
A sleeping peripheral stops its telemetry; the cache then expires. Polling raw VBUS
does not itself add peripheral sleep prevention or a new wake source.

Local regression tests compile the actual module against API stubs and parse its
HID descriptor (no firmware toolchain or external Python packages needed):

```sh
python3 -B -m unittest discover -s tests/ble_split_battery -v
python3 -B -m unittest discover -s tests/usb_battery -v
python3 -B -m unittest discover -s tests/split_battery -v
# Or, when Python/GCC are not installed:
nix shell nixpkgs#python3 nixpkgs#gcc --command python3 -B -m unittest discover -s tests/usb_battery -v
```

See `tests/usb_battery/README.md` and `tests/split_battery/README.md` for coverage,
limitations and FHS/Nix environment troubleshooting. These tests do not replace a
Zephyr firmware build or USB enumeration on hardware.

### Limitations

- **Standard BAS 1.1 (`0x2BED`) remains central-only.** Both USB (`HID_2`) and
  the encrypted BLE GATT service (`60f554b9-ec21-443a-b22f-2eb6d9b88d27`) expose
  one peripheral via the private input-split relay. More than one peripheral is
  deliberately rejected at compile time instead of merging their states.
- **Right-half VBUS sensing is not hardware-verified.** Reading the nRF POWER
  register bypasses ZMK's central-only USB dependency, but it cannot establish that
  a particular board physically routes its charging connector to that detector.
- **Managed Hatsu halves report the charger phase on USB and Qi.**
  Other builds infer wired power from VBUS.
- **Qi source detection is specific to Hatsu.** Standard BLE reports
  the charge phase and leaves the wireless source field `UNKNOWN`. The
  diagnostic control reports the inferred source. Right Qi remains unverified.
- **USB reports require a central data connection**, not a charge-only cable. The
  right half additionally requires a live internal split link. The separate BLE
  central signal remains available without a USB host connection.

## Build pipelines

`build-all.yml` is the only automatic entry point for pushes and pull requests.
It checks `.github/build-filters.yml` and calls each affected board workflow once:

- Shared layouts, behaviors, combos, manifest, charge-state sources
  (`src/charge_state.c`, `src/ble_split_battery.c`, `src/usb_battery.c`,
  `src/split_battery.c`), split telemetry
  behavior, headers, bindings and `config/telemetry/**`, module metadata,
  build-system files, or `.github/**` changes → all three boards, including Hatsu.
- Board-only changes → only affected boards, even when several boards change together.
- Shared plus board-only changes → all three boards, with no duplicate board jobs.
- Unrelated changes → path check only; no firmware builds.

Board workflows are reusable and also support manual `workflow_dispatch` runs:

- `build-hatsu.yml` → `build-hatsu.yaml` (includes Hatsu `settings_reset` images).
- `build-zen.yml` → `build-zen.yaml`.
- `build-tractyl.yml` → `build-tractyl.yaml`.

Selected board pipelines run sequentially: Hatsu, then Zen, then Tractyl. ZMK's
upstream artifact merge reads run-wide inputs, so parallel board pipelines can
interfere with each other's artifact downloads. Each board waits for the previous
pipeline, including its merge job. Skipped boards do not block selected boards;
a failed pipeline stops later boards to avoid merging incomplete leftovers.
Builds within one board's matrix can still run in parallel.

Manual **Build All** selects all three board workflows. `build-hatsu-debug.yml` and
`build-reset.yml` remain manual-only. Manually requested runs are independent;
they are not deduplicated against automatic runs. `build.yaml` is a legacy Zen +
Tractyl matrix; the automatic workflow uses the three board-specific matrices.

Each board workflow uses `zmkfirmware/zmk/.github/workflows/build-user-config.yml@main`
with `build_matrix_path` + `config_path: config`. Artifacts keep their board-specific
names: `hatsu-firmware`, `zen-firmware`, and `tractyl-firmware`.

Run `python3 -B -m unittest discover -s tests -v` for workflow routing,
charger simulations, keymaps and host tools. Use GCC, Python with PyYAML, Bash and either `sha256sum`
or `shasum`. Install `jq` and `tclsh` to include the Waybar and OpenOCD mock
tests. No debugger or keyboard is needed. Check workflow syntax with
`actionlint .github/workflows/*.yml`.

Local history from `zmk-config-hatsu` (MiaoBreak credits), `zmk-config-zen-2`, `zmk-config-tractyl` merged.

## Credits

Hatsu: [MiaoBreak](https://github.com/hlord2000/MiaoBreak) (hlord2000 / ashleymcdonald) — AW20216S, CW2015, bootloader. See `bootloader/` and `AGENTS.md` gotchas (≤8 char behavior names, `GPREGRET 0x57`, `CONFIG_SETTINGS` both halves, `zmk,physical-layout`).

Zen: Corneish Zen v2 low-profile.

Tractyl: [badjeff pmw3610](https://github.com/badjeff).

## Flashing

- Hatsu: hold **SYSTEM** and press top-row position **3** (left, E) or **8** (right, I). Copy the matching UF2 to `AM_HATSU`. `settings_reset` UF2 wipes bonds if pairing is stuck.
- Zen/Tractyl: double-tap reset → copy UF2 (see upstream docs).
- If `CI` fails: `gh run view <id> --log-failed | grep -i error`.
