# Stoots Yeti — custom firmware

Custom replacement firmware for the [Stoots Yeti](https://stootsconcept.fr) caving/mountaineering headlamp, running on its stock **PIC12F1501** microcontroller. Reproduces the behavior described in the official manual (simple mode, hidden mode, battery test, regulated brightness) with a few personal adaptations.

> **Disclaimer**: flashing this firmware erases the manufacturer's firmware and voids the warranty. Read the stock chip with a PICkit first (`CP` may or may not allow it) — it is your only backup, and it is the manufacturer's copyrighted work: keep it private, never publish it. A headlamp is life-safety equipment in a cave: this firmware comes **without any warranty** (see `LICENSE`). Use at your own risk.
>
> This is an unofficial hobby project, **not affiliated with or endorsed by [Stoots Concept](https://stootsconcept.fr)**. No manufacturer code was used: the firmware was written from scratch, from the public user manual's described behavior and bench measurements on the author's own lamp.

## Hardware

| Pin | Function |
|-----|----------|
| RA0 | Red LED — the manual's 100 lm "red spot" (PWM2, direct drive) |
| RA1 | Not wired (ICSPCLK only) |
| RA2 | 2 center wide-angle LEDs (PWM1, direct drive) |
| RA3 | Button (input-only, press = GND, internal pull-up) |
| RA4 | 3rd wide-angle LED (PWM3, direct drive) |
| RA5 | Spot LED via ST LED2000 current-regulated driver (PWM4) |

Battery sensing uses **no pin at all**: the PIC runs directly off the single Li-ion cell, and the ADC measures the internal 1.024 V fixed voltage reference (FVR) against VDD. The reading rises as the battery discharges. Temperature monitoring uses the PIC's internal temperature indicator, tracked relative to a cold reference captured once per chip and normalized by battery voltage.

## User interface

- **Battery insertion**: battery gauge — 1 to 4 red flashes for 25/50/75/100 % charge (also confirms the battery makes contact). The gauge plays on power-on reset only: after a *quick* swap the chip may still be running on the input capacitors' residual charge (sleep draw is ~1.4 µA, which stretches it to minutes) and no gauge appears. To force it, hold the button ~2 s while disconnected — the awake current drains the residue instantly.
- **Off → on**: 5 rapid presses (electronic lockout against accidental turn-on in a bag); the lamp turns on immediately on the 5th, at the last level used. Each press while locked blips the red LED — "alive but locked", as opposed to a dead battery.
- **Off → hidden mode**: long press (≥ 1 s). Entry plays the battery test: 1–4 red flashes for 25/50/75/100 % charge.
- **On** (both modes): **1 click = level up, 2 rapid clicks = level down**, cyclic both ways; **3 rapid clicks = battery gauge** (1–4 red flashes, as at battery insertion). The action executes ~0.5 s after the last click (the multi-click window). In simple mode the white drops to the lowest flood level while the gauge plays, so the red flashes show in the beam; the reading is taken under the current load, so a bright level reads slightly lower than the same cell at rest. A click cuts the gauge short. Long press = off, confirmed by a red flash played 2 s after everything goes dark ("really off now").
- **Simple mode levels**: ~50 → 200 → 400 → 800 → 1400 lm (wide angle) → spot.
- **Hidden mode levels**: steady red 10 lm → red spot 100 lm → faint white (single wide-angle LED, 15 mA measured → ~12 days on a charge; it fades with the battery, down to ~2 mA at 2.94 V — barely usable but still light, a last resort that lasts days on a nearly empty cell) → a second, brighter white on the same single LED (6.7 mA measured at 3.76 V → ~4 weeks on a charge) → blinking red.
- **Low battery**: red flash every 2 s (simple mode); every 10 s once in survival mode, so "low" and "critical" are told apart at a glance.
- All lighting transitions are ramped (~0.25 s full scale, cross-fade between beams); red signaling is intentionally instantaneous and discreet (`BLIP_DUTY`), except the blinking-red level which is a full-power beacon.
- When off and idle the PIC deep-sleeps (about 1.3–1.4 µA measured for the whole lamp), woken by the button.

## Features

- **Constant-brightness regulation**, fitted to bench measurements rather than a 1/VBAT model (this drive stage swallows the head of every PWM pulse, less so as the voltage falls, so the low levels are naturally self-compensating below nominal): below 3.7 V the upper levels get a multiplicative duty boost while low duties are left alone; above 3.7 V all levels get a small additive boost (+4 duty at 4.2 V, tapering to 0) that cancels the fresh-cell dimming. Verified flat at level 1: ~35 mA at 4.2, 3.7 and 3.3 V. The spot is not compensated — the LED2000 regulates its own LED current.
- **Thermal derating**: if the die temperature rises ~50 °C above the cold reference, white channels are capped at ~40 % duty (25 °C hysteresis). The cold reference is hard-coded per chip after a one-point calibration (`TS_REF_A0/M0`), so screwing a battery onto a hot lamp cannot skew it. Setting both to 0 selects a self-learning fallback instead (the reference converges toward the coldest state ever seen).
- **Survival mode**: announced by 3 rapid red flashes when it engages, and the battery gauge (3 clicks, or hidden-mode entry) answers with those same rapid flashes while it lasts; below ~3.0 V (three consecutive 1 s readings, so one glitched sample cannot trigger it) every simple-mode level (the spot included) becomes the lowest flood level, and in hidden mode the red spot and the blinking red both become the steady dim red (no full-power red while it lasts) — protects unprotected cells from deep discharge while never leaving you in the dark. It stays latched while the lamp is on; it is released when the lamp, turned off, reads a healthy battery (≥ ~3.65 V unloaded), so a quick battery swap or an off/on on a cell that merely sagged under load restores the full levels.
- **Software watchdog** (2 s) while awake: a firmware hang resets the chip instead of freezing the lamp; disabled during sleep to preserve the ~1.3 µA standby draw.
- **Spot color stability**: the spot runs at 78 % duty, not 100 %. At full duty on a charged cell the LED2000 has no voltage headroom left (dropout): the LED current is resistive-limited and climbs as the junction heats, fading the beam from yellow to grey within seconds. The cap sheds ~20 % power for only ~8 % light and keeps the color stable (bench-verified, reproducible on every spot cycle).
- All tunables (press counts, timings, level tables, thresholds) are `#define`s / tables at the top of `main.c`.

## Runtimes (measured)

Measured on the calibrated firmware (July 2026) with a Nordic PPK2 for the
low-power states and the lab supply's ammeter above the PPK2's ~1 A source
limit. Cell: 1× 21700, 4900 mAh rated; runtimes are computed on **4500 mAh**
as a safety margin. Plan on ~10 % less again in a cold cave.

| State | Avg draw | Runtime |
|-------|----------|---------|
| Off (deep sleep) | 1.3–1.4 µA | years — the cell's self-discharge dominates |
| Hidden faint white (~10 lm) | 15 mA | ~12 days |
| Hidden second white | 6.7 mA (at 3.76 V, December 2026) | ~4 weeks |
| Level 1 (~50 lm) | 37 mA | ~5 days |
| Level 2 (~200 lm) | 244 mA | ~18 h |
| Level 3 (~400 lm) | 500 mA | ~9 h |
| Level 4 (~800 lm) | 960 mA | ~4.5 h |
| Level 5 (~1400 lm) | 1.73 A | ~2.5 h |
| Spot (78 % duty) | ~1.3 A | ~3.5 h |

The low-battery warning starts around 3.3 V; below ~3.0 V survival mode
stretches the last few percent of the cell into many more hours of
minimum-level light. Measurement notes: the instantaneous PWM pulses peak at
0.7–1.3 A even on the lowest levels — read *averages*, not peaks (a PPK2's
"max" field is misleading here), and don't source the high levels from a
PPK2: its ~1 A limit sags, which the firmware reads as a dying battery.

## Building

MPLAB X (≥ 6.30) project, XC8 v4.00, PIC12-16F1xxx DFP 1.8.254. Three ways to build:

- **Nix** (x86_64 Linux with flakes): `nix build` writes every hex file plus a `sizes.txt` usage report to `result/`. `nix develop` (or direnv, via the `.envrc`) opens a shell with `xc8-cc` and the device pack configured; then run `./build.sh`. `nix develop .#ide` adds the MPLAB X IDE (`mplab_ide`, also `nix run .#mplab`) for flashing — heavy, MPLAB X is installed on first use. The toolchain comes from [nix-microchip](https://github.com/angelodlfrtr/nix-microchip); the installers are Microchip's proprietary downloads, fetched at build time. For a PICkit inside the IDE, install the udev rules shipped in `mplab-x-unwrapped` (NixOS: `services.udev.packages`).
- **MPLAB X IDE**: open the project and build.
- **Plain shell**: `XC8=… DFP=… ./build.sh`, pointing at your own installs (see the script header).

`./build.sh` compiles all variants, reports flash/RAM usage and fails on any warning:

- `build/cli/yeti.hex` — lite variant (`BATT_CAL` forced to 0)
- `build/cli/yeti_full.hex` — the production firmware (`BATT_CAL 1`, `-Os`)
- `build/cli/calibration.hex` — throwaway helper (`calibration.c`) that blinks the raw ADC and thermal readings on the red LED, so calibration needs no debugger

See `TESTING.md` for the full bench bring-up and calibration protocol.

Two build variants, controlled by `BATT_CAL` in `main.c` (ships with 1 — the MPLAB project must therefore build at optimization level **s**, size):

| Variant | Contents | Flash | Required optimization |
|---------|----------|-------|----------------------|
| `BATT_CAL 0` | UI + ramps + sleep only | ~80 % | `-O0` OK |
| `BATT_CAL 1` | + battery test, warning, regulation, thermal derating | ~97.1 % | **`-Os` mandatory** (overflows at `-O2`) |

The chip has 1024 instruction words and 64 bytes of RAM; the code deliberately avoids division, uses 8-bit duty math and `__bit` booleans to fit.

## Flashing

`LVP = OFF` is required (with LVP on, RA3 stays MCLR and every button press resets the chip), so programming uses high-voltage entry — the normal mode of any PICkit. First bring-up is safest at 3.3 V bench supply: all logic is testable and the white LEDs barely conduct, so even an inverted driver polarity (fix: `PWMxPOL`) cannot cause damage.

## Calibration status

**Calibrated on the author's lamp (July 2026)** — values live in `main.c`:

1. `BATT_ADC_*` thresholds rescaled to the chip's measured FVR (multimeter-read voltages at three points; k = ADC×V = 1055.3 vs 1047.5 theory).
2. `SIMPLE_FLOOD` duties re-derived from measured current at 3.7 V (the drive stage swallows short pulses, so current vs duty is strongly sub-linear at low duty) and approved by eye.
3. Thermal cold reference hard-coded (`TS_REF_A0/M0 = 84/71`, captured with `calibration.hex` at ~20 °C — no debugger needed).

These values are chip/lamp-specific; for another lamp, see the note at the end of `TESTING.md` (duty tables transfer, thresholds and thermal reference do not — capture that lamp's own `TS_REF_*` with `calibration.hex`, or set both to 0 for self-learning).

## Possible improvements

Known, deliberately-unfixed imperfections, in rough priority order. The flash
budget is tight: about **30 words spare** at `-Os`, so anything new must
stay small.
- **Loaded battery-box validation** (TESTING.md phase 5) is still open: the
  low-battery warning onset and the survival-mode latch have been exercised on
  the lab supply, but not yet on the real cell under load, where sag moves the
  onset earlier.
- **Spot duty fine-tuning**: 200/255 is the first value that held the color
  stable; the true optimum (most light at stable color) may sit slightly
  higher. Bench procedure: raise in steps of ~10, watch for the yellow→grey
  fade and the tell-tale current creep over the first 5 s.

## License

GPL-3.0-or-later — see [`LICENSE`](LICENSE). Copyright © 2026 The
stoots-yeti-custom-firmware contributors. Provided **without any warranty**, express or implied.
"Stoots" and "Yeti" are the trademarks of their owner, used here only to
identify the hardware this firmware targets.
