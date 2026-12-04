# AGENTS.md

This file provides guidance to AI coding agents working with code in this repository.

## What this is

Custom firmware for a **Stoots Yeti** caving headlamp, replacing the stock firmware. Target: **PIC12F1501** (8-pin SOIC), compiled with **XC8 v4.00** as an MPLAB X (v6.30) project. All logic lives in a single `main.c`; the user-facing comments and UI follow the stock lamp's manual (two modes: "simple" and "caché"), adapted per the owner's preferences (5 rapid clicks to unlock/turn on, long press to turn off).

## Build

The normal build is through the MPLAB X IDE (open project → Build). On this NixOS machine, `make` from a plain shell **fails** ("Could not start dynamically linked executable"): MPLAB's bundled make only runs inside its FHS wrapper. From the CLI, use the flake: `nix develop` (or direnv) puts `xc8-cc` on PATH and exports `XC8`/`DFP`, then run `./build.sh`; `nix build` runs the same script in the sandbox and is also the flake's `checks` output. The toolchain comes from the `xc8` branch of `github:angelodlfrtr/nix-microchip` (XC8 4.00, MPLAB X 6.30); the device pack is a standalone `.atpack` pinned in `flake.nix` (1.8.254, the same MPLAB ships — output is byte-identical). `nix develop .#ide` / `nix run .#mplab` launch the IDE. To invoke XC8 by hand inside the dev shell:

```sh
$XC8 -mcpu=12F1501 -mdfp=$DFP -std=c99 -O0 -Wall -ginhx32 -o /tmp/test.hex main.c
```

**Always verify all variants after any change** — run `./build.sh`: it compiles the lite variant (`BATT_CAL` forced to 0, `-O0`), the full build (`BATT_CAL` forced to 1, `-Os`) , the same with the self-learning thermal reference (`TS_REF_*` forced to 0) and the throwaway `calibration.c` helper, reporting sizes and failing on any warning. `main.c` ships with `BATT_CAL 1` (bench-calibrated, the production firmware), which **only fits at `-Os`** (it overflows at `-O2` since the December 2026 fixes; `-Os` works on the free XC8 4.00 licence) — the MPLAB project must be set to optimization level s (Project Properties → XC8 Compiler → Optimizations). `calibration.c` is deliberately NOT in the MPLAB project. The bench protocol lives in `TESTING.md`.

There are no tests; verification = clean compile with no warnings + the memory summary staying under 100%.

## Hard resource constraints

1024 words flash, 64 bytes RAM. The full build sits at ~96.6% flash / ~88% RAM at `-Os`. Existing code deliberately uses:
- 8-bit duty values (written to `PWMxDCH` only), never 16-bit
- no division or modulo (XC8's div library alone overflows the flash) — reciprocal multiplies with compile-time constants (`COMP_K`), cross-multiplication instead of ratios (`temp_check`), compare-and-reset instead of `%`
- `__bit` for global/static booleans (packed 8 per byte; **not allowed** for non-static locals)

About 35 words are spare. That margin exists only because of `-Os`; there is no further compiler lever, so keep new code small.

## Hardware facts (measured/derived, do not "fix" without evidence)

| Pin | Function | PWM |
|---|---|---|
| RA0 | Red LED = the manual's 100 lm "spot rouge", not just an indicator | PWM2 |
| RA1 | **Not wired** (ICSPCLK only, measured 0 V) | — |
| RA2 | 2 wide-angle LEDs | PWM1 |
| RA3 | Button, input-only, press = GND, internal pull-up | — |
| RA4 | 3rd wide-angle LED | PWM3 |
| RA5 | Spot LED via ST LED2000 driver | PWM4 |

- **Battery sensing is pin-less**: PIC runs directly on VBAT; ADC reads the internal FVR (1.024 V) against VDD. Reading **rises** as battery voltage drops (`ADC = 1023×1.024/VBAT`). All thresholds/comparisons are inverted accordingly.
- The **spot channel is never voltage-compensated**: the LED2000 regulates LED current itself. Only flood and red (direct drive) get `comp_duty()`.
- All four PWMs share Timer2 → single frequency, kept at **~976 Hz** because the LED2000 dimming input loses linearity above ~1 kHz. The same Timer2 interrupt is the 1 ms system tick.
- Config bits: `LVP = OFF` is **mandatory** — with LVP on, `MCLRE` is ignored and RA3 stays a reset pin (button would reset the chip). Programming therefore requires high-voltage entry (a PICkit's normal mode).

## Architecture of main.c

Single 1 ms tick (Timer2 ISR sets a `__bit` flag; main loop runs the tasks): `button_update` → `batt_update` (if `BATT_CAL`) → `red_signals_update` → `ramp_update`. When off and fully idle, `sleep_if_idle()` puts the PIC in SLEEP with interrupt-on-change wake on RA3 — sleep is **blocked while a click sequence is pending** (`click_window > 0`), otherwise the frozen timer would let clicks accumulate across hours and defeat the 5-click lockout — and, for the same reason, **until the debounced button state (`btn_down`) is released**, not just the raw pin (otherwise `press_ms` freezes mid-press and short presses add up to a long one across sleeps). Two hard-won sleep rules (bench-verified, do not undo): after every wake, `click_window` is reloaded as an **awake-hold** — without it the loop re-arms SLEEP within µs and RA3 contact bounce ping-pongs the chip in/out of sleep, losing presses; and `sleep_if_idle` waits one tick before SLEEP so the last PWM duty write crosses the **double-buffered** PWM registers (latched on Timer2 rollover) — sleeping earlier freezes Timer2 with the previous duty active and an LED stuck on. Sleep entry itself runs with **GIE off** (arm IOC, clear `IOCAF`, re-read the pin, then SLEEP): the IOC flag is only a wake-up source and never vectors to the ISR, so a press landing during entry cannot be lost.

- All brightness changes go through `duty_tgt[]` and are ramped by `ramp_update` (1 duty step/ms, cross-fades included). Red **signaling** (blink, battery-test flashes, off-confirmation, low-batt warning) intentionally bypasses the ramp via `pwm_force`; `red_signals_update` arbitrates those by priority and resets its shared timer on signal change.
- Levels are flattened 1-D tables (`SIMPLE_FLOOD` for the simple-mode flood duties, `CACHE_RED` for the hidden-mode red duties); the spot is just the last "simple" level, the blinking red is the last "caché" level (`CACHE_BLINK_IDX`).
- Thermal protection (`temp_check`) uses the PIC's uncalibrated internal temperature indicator, normalized against VBAT by cross-multiplication. The cold reference is hard-coded per chip in `TS_REF_A0/M0` (captured with `calibration.hex`). Setting both to 0 selects a self-learning fallback (~16 words more, fits at `-Os`; `build.sh` compiles it as a fourth variant so it cannot silently break).

## Calibration status (July 2026: done, values in main.c)

Bench-calibrated on the owner's lamp (see TESTING.md phases 0–4, all completed): stock firmware backed up (CP was off), `BATT_ADC_*` rescaled to the chip's measured FVR (k = ADC×V = 1055.3 vs 1047.5 theory), `TS_REF_A0/M0 = 84/71` hard-coded (compiles out self-learning), duty tables re-derived from measured current (the drive stage swallows short pulses — current vs duty is strongly sub-linear at low duty; duty ≤ ~10 on the whites is invisible). These values are **chip/lamp-specific**: for another lamp see "Reusing calibration on another lamp" at the end of TESTING.md. Remaining: phase 5 (21700 pack validation — survival mode and loaded low-batt warning onset).

## Bench validation (December 2026, firmware at 982 words, `-Os`)

Verified on the owner's lamp after the December 2026 review fixes: wake from sleep (single blip, no lost presses), the lockout across sleeps (two short presses no longer add up to a long one), long-press on/off cycles, 1/2/3-click handling with the 500 ms window, the on-demand gauge, steady levels 1–2 (the 1 s compensation twitch is gone), the low-battery warning (onset between 3.26 V and 3.22 V: the /4 rounding plus one hysteresis step, not the nominal 3.3 V), survival mode end to end (3-reading filter, 3 rapid flashes, level 1 at ~33 mA, 10 s flash, latch at 3.7 V, release by off/on), the compensation sweep (level 3 holds its brightness from 4.2 V down to 3.3 V), and sleep current (1.32 µA whole lamp). Measured along the way: the hidden-mode faint white draws ~2 mA at 2.94 V — barely usable, deliberately left uncompensated as a last-resort level.

**Not yet verified on hardware**: the same-phase battery/temperature sampling (no thermal run at spot/level 4 reported) and phase 5 on the 21700 pack. The power-on gauge only plays on a real reset: a quick battery swap leaves the chip asleep on the board's capacitance (press the button with the battery out to force one).

Bench facts worth keeping: a series multimeter's burden voltage collapses the direct-driven LED current (measure with the supply's ammeter); MPLAB must **Program**, never Debug (no MCLR, debug lines are the button and red LED); "Supported Debug Header" must be None; the PICkit 5 needed its own firmware update before it would recognize the 12F1501's device ID (0x2CC0).

## MPLAB project-file gotchas

Never edit files under `nbproject/` while the project is open in MPLAB — the IDE rewrites them from its in-memory model and will clobber external changes (this already bit once: it regenerated makefiles with an empty source list, and the genesis checksum then blocked regeneration). If it happens again: `nbproject/configurations.xml` is the source of truth for the file list; `Makefile-default.mk` may need its `SOURCEFILES`/`OBJECTFILES`/compile rules restored by hand, and the project closed/reopened in the IDE.
