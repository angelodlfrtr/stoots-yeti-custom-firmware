# Bench bring-up & calibration protocol

Work through these phases in order. Equipment: PICkit (high-voltage programming
— the default), multimeter, adjustable lab supply with current limiting, and
the 1× 21700 battery box.

## Phase 0 — Backup the stock firmware (IRREVERSIBLE IF SKIPPED)

1. Connect the PICkit (RA0 = ICSPDAT, RA1 = ICSPCLK, RA3 = VPP, + VDD/VSS).
2. MPLAB IPE → PIC12F1501 → **Read**, then File → Export → Hex.
3. If it reads back all zeros/garbage, code protection is on: the stock
   firmware cannot be saved. Decide knowingly before erasing.
4. Also note the stock configuration bits shown by the IPE (LVP in particular).

## Phase 1 — First flash and logic tests @ 3.3 V (risk-free)

Lab supply at 3.3 V, current limit ~200 mA. White LEDs barely conduct at this
voltage, so even a wrong driver polarity cannot damage anything.

1. Flash `build/cli/yeti.hex` (the BATT_CAL=0 variant).
2. **Polarity check**: after power-up the lamp must stay dark. If any LED goes
   full on → driver polarity is inverted → set the matching `PWMxPOL` bit in
   `pwm_init()` and reflash.
3. Button logic: 5 rapid presses → lamp turns on (wide angle). Each press
   while locked must blip the red LED briefly.
4. Short press cycles the 6 simple levels (5 white + spot), with smooth ramps
   and a cross-fade into the spot level.
5. Long press → off, one red confirmation flash.
6. Long press from off → hidden mode: red, red bright, faint white, blinking
   red. Short press cycles, long press turns off.
7. Leave it off 1 min, press once: the red blip proves it wakes from sleep.
8. Optional: measure sleep current (µA range in series) — expect about 1.3–1.4 µA for the whole lamp (the chip alone is typically 0.25–0.4 µA; the rest is the board).

## Phase 2 — Brightness levels @ realistic voltage

Lab supply at 3.7 V. Start with the current limit at ~300 mA and raise it
step by step as you climb the levels (full power needs ~3 A headroom).

1. Step through all levels; note the current drawn at each, read on the
   supply's own ammeter. Do NOT put a multimeter in series: its burden
   voltage collapses the direct-driven LED current and the readings come
   out far too low.
2. Full wide-angle level should draw roughly 1.5–1.75 A at 3.7 V (≈ 6 W;
   bench-measured on the reference lamp). Clearly higher → lower the
   `SIMPLE_FLOOD` max duty or extend compensation below 1.0×.
3. Tune `SIMPLE_FLOOD` / `CACHE_RED` duty values by eye (levels should feel
   like 50/200/400/800/1400 lm and the manual's hidden levels).
4. Keep full-power runs short; check the alu block temperature by hand.

## Phase 3 — ADC calibration (flash `build/cli/calibration.hex`)

The calibration firmware blinks numbers on the red LED: each digit = that many
slow flashes, zero = one short flicker, 1 s between digits.

1. Dial the supply to 4.2 V, 3.7 V, 3.3 V and 3.0 V. At each point, write
   down the voltage measured at the lamp input and the blinked battery ADC
   value (short press to repeat).
2. Compare one point against theory: `ADC_theory = 1047.5 / V`. Compute
   `ratio = measured / theory`, then multiply ALL `BATT_ADC_*` defines in
   `main.c` by that ratio (the FVR tolerance is a pure scale factor).
3. **Lamp cold (~20 °C)**: long press → blinks the thermal value `a`.
   Write it into `TS_REF_A0`. Then `TS_REF_M0` = (battery ADC at that same
   moment) / 4, rounded down.

## Phase 4 — Final firmware

1. In MPLAB: Project Properties → XC8 Compiler → Optimizations → level **s** (size)
   (the calibrated build only fits at -Os; it overflows at -O2 and below).
2. In `main.c`: set `BATT_CAL 1` (and the values from phase 3).
3. `./build.sh` → verify both variants still fit → flash `yeti_full.hex`.
4. Verify: battery gauge flashes at power-up; battery gauge on 3 clicks while on (white drops to the lowest level while it plays, then returns); battery test on hidden-mode
   entry; brightness stays constant as the supply is dialed down from 4.2 V
   to 3.3 V (compensation); survival mode engages below ~3.0 V and stays
   latched until the lamp, turned off, reads ≥ ~3.65 V (or a power cycle).

## Phase 5 — Battery box validation (1× 21700)

1. Confirm the cell is protected or the box has a protection board (the
   firmware's survival mode caps brightness below ~3.0 V but cannot cut the
   drain to zero while the lamp is on).
2. Short full-power runs; check thermal derating kicks in when the block
   gets seriously hot (cap at ~40 % duty) and releases after cooling. No
   multimeter in series (burden voltage, see phase 2): if a current reading
   is wanted on the pack, use a shunt of 10 mΩ or less or a DC clamp meter,
   otherwise skip it — the currents are already known from phase 2.
3. Run the lamp down to the warning (red flash every 2 s; every 10 s in survival mode) and into survival, which is announced by 3 rapid red flashes;
   mode (lowest flood level at every simple level incl. the spot, latched while on; released by off/on only once the cell reads ≥ ~3.65 V unloaded) — verify both.

## Reusing calibration on another lamp

- `SIMPLE_FLOOD` / `CACHE_RED` duty tables: board-level property → **reusable**
  as-is on any lamp of the same model.
- `BATT_ADC_*` thresholds: the measured correction compensates THIS chip's
  FVR error → on another lamp the theoretical defaults work, within the
  FVR tolerance. The datasheet (DS40001615C, D003) allows −11 % / +7 %, so
  in the worst case the 3.0 V survival threshold really trips anywhere
  from 2.67 V to 3.21 V and the 3.3 V warning from 2.94 V to 3.53 V. Most
  chips are far closer (the reference lamp measured +0.7 %), but only
  phase 3 (~10 min) tells which one you have: redo it for a trustworthy
  gauge, and always on an unprotected cell.
- `TS_REF_A0/M0`: strictly per-die (uncalibrated temperature indicator) →
  **never transferable**. Capture the lamp's own pair with `calibration.hex`
  (phase 3, step 3 — a few minutes, lamp cold at ~20 °C) and hard-code it.
  Until that is done, set BOTH to 0: the firmware then self-learns the
  reference (it converges toward the coldest state it has seen). The
  captured pair is better — it cannot be skewed by a hot battery insertion.
