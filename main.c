/*
 * Custom firmware for the Stoots Yeti headlamp — PIC12F1501T-I/SN @ XC8
 *
 * Copyright (C) 2026 The stoots-yeti-custom-firmware contributors
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version. It is distributed WITHOUT ANY WARRANTY —
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
 * PARTICULAR PURPOSE. See the LICENSE file for the full text.
 *
 * Unofficial project, not affiliated with or endorsed by Stoots Concept.
 *
 * Pinout (traced on the board):
 *   RA0 -> red LED (the 100 lm "red spot")  (PWM2)  [also ICSPDAT]
 *   RA1 -> not wired (ICSPCLK only)
 *   RA2 -> 2 center wide-angle LEDs         (PWM1)
 *   RA3 -> button, input-only, press = GND (internal pull-up)
 *   RA4 -> 3rd center wide-angle LED        (PWM3)
 *   RA5 -> spot LED via ST LED2000 driver   (PWM4)
 *
 * PWM: all 4 modules share Timer2 -> one common frequency, ~976 Hz.
 * Deliberately low: the LED2000 dimming input stays linear up to ~1 kHz,
 * and 976 Hz shows no visible flicker on the direct-driven LEDs.
 * Duty cycles are handled as 8 bits (0..255): plenty for lamp levels, and
 * 8-bit arithmetic keeps the code small (this chip has only 1K words of
 * flash).
 *
 * User interface (based on the Stoots manual, adapted):
 *   - off : 5 rapid presses -> SIMPLE MODE (accidental-turn-on lockout);
 *           each press blips red ("alive but locked")
 *           long press      -> HIDDEN MODE (preceded by the battery test
 *                              when calibrated: 1 to 4 red flashes)
 *   - on  : 1 click = next level (cyclic), 2 clicks = previous level,
 *           3 clicks = battery gauge (when calibrated)
 *           long press  = turn off (confirmed by a red flash)
 *   - simple mode : 50 lm -> 200 -> 400 -> 800 -> 1400 -> SPOT
 *   - hidden mode : red 10 lm -> red spot 100 lm -> faint white
 *                   -> white ~7 mA -> blinking red
 *   - battery insertion (when calibrated): battery gauge, 1 to 4 red flashes
 *   - low battery (when calibrated): red flash every 2 s in simple mode,
 *     every 10 s once in survival mode
 *   - critical battery (when calibrated): 3 rapid red flashes, then survival
 *     mode, lowest flood level
 *     only, latched until a healthy battery is seen with the lamp off
 *   - off: SLEEP, woken by interrupt-on-change on the button
 *   - software watchdog (2 s) while awake: a hang resets instead of freezing
 *
 * Pin-less battery sensing: the PIC runs directly off the battery
 * (VDD = VBAT). The ADC measures the fixed internal reference FVR (1.024 V)
 * against VDD -> reading = 1023 x 1.024 / VBAT, which RISES as the battery
 * DISCHARGES. No divider, zero standby drain.
 *
 * Regulation (when BATT_CAL): the duty of the direct-driven channels (wide
 * angle, red) is compensated by the measured battery voltage (1x/s) to keep
 * brightness constant during discharge, like the stock firmware. The spot
 * via LED2000 is already current-regulated by the driver itself.
 */

// CONFIG1
#pragma config FOSC = INTOSC    // Internal oscillator
#pragma config WDTE = SWDTEN    // Watchdog under software control: armed
                                // while awake (2 s), off during SLEEP
#pragma config PWRTE = ON       // Power-up timer enabled
#pragma config MCLRE = OFF      // RA3 = digital input (NO reset on button)
#pragma config CP = OFF         // No read protection
#pragma config BOREN = NSLEEP   // Brown-out reset while running, off in
                                // sleep (saves ~6 uA of standby drain)
#pragma config CLKOUTEN = OFF

// CONFIG2
#pragma config WRT = OFF
#pragma config STVREN = ON
#pragma config BORV = LO
#pragma config LPBOR = OFF
#pragma config LVP = OFF        // MANDATORY: with LVP=ON, MCLRE is ignored
                                // and RA3 stays a reset pin. High-voltage
                                // programming required (PICkit normal mode).

#include <xc.h>
#include <stdint.h>
#include <stdbool.h>

#define _XTAL_FREQ      16000000UL

// --- Settings ----------------------------------------------------------------

#define DEBOUNCE_MS     40      // button debounce time (integrator: the state
                                // must hold this long without a single flicker
                                // before adoption — generous, the switch is
                                // low quality and bounces a lot)
#define LONG_PRESS_MS   1000    // long-press duration
#define CLICK_WINDOW_MS 500     // max delay between presses of a sequence
#define ON_CLICKS       5       // successive presses required to turn on
#define BLINK_MS        250     // blinking red half-period
#define ALERT_MS        70      // survival-mode alert: half-period of its
                                // 3 rapid red flashes
#define LOWBATT_MS      2000    // low-battery red flash period
#define LOWBATT_CRIT_MS 10000   // same, once in survival mode
#define OFF_FLASH_MS    150     // duration of the power-off confirmation flash
#define OFF_FLASH_DELAY 2000    // dark wait before it: detaches the "I am
                                // really off" confirmation from the ramp-down
#define LOCK_BLIP_MS    50      // red blip on each press while locked
                                // ("alive but locked", vs. a dead battery);
                                // also the awake-hold after a wake, so it
                                // must outlast the worst contact bounce
#define BLIP_DUTY       25      // brightness of the lock blip and of the
                                // power-off confirmation flash (out of 255;
                                // the red LED is the 100 lm red spot, keep
                                // these discreet)
#define SLEEP_ENABLE    1       // 0 = never SLEEP (bench diagnostic: rules out
                                // the whole sleep/wake path)

// Battery thresholds: ADC reading of the FVR (1.024 V) with VDD as reference.
// Formula: ADC = 1023 x 1.024 / VBAT -> the reading RISES as VBAT drops.
// Defaults computed from the formula (FVR is -11/+7% worst case per the
// datasheet; refine by comparing the actual reading at a known voltage).
// BATT_CAL 0 disables the battery test,
// the low-battery warning and the compensation.
// WARNING: BATT_CAL 1 only fits at -Os (size optimization, ~90 % of flash);
// it overflows at -O2 and below. Set the MPLAB project to level "s".
#define BATT_CAL        1
// Bench-calibrated 2026-07 against multimeter voltages (3.26/3.70/4.16 V
// -> ADC 322/287.5/253): k = ADC x V = 1055.3 (theory 1047.5, i.e. this
// chip's FVR reads 1.032 V, +0.7%). Thresholds = k / V. Chip-specific:
// on another lamp recompute k (or fall back to the theoretical defaults).
#define BATT_ADC_NOM    285     // 3.7 V: levels are tuned at this voltage
#define BATT_ADC_LOW    320     // 3.3 V: low-battery warning (adc > threshold)
#define BATT_ADC_CRIT   352     // 3.0 V: survival mode, latched while on
                                // (prevents oscillation as the voltage
                                // recovers when unloaded); cleared with
                                // the lamp off at BATT_ADC_25 or better
#define BATT_ADC_25     289     // ~3.65 V: battery-test thresholds
#define BATT_ADC_50     278     // ~3.80 V  (adc <= threshold -> extra flash)
#define BATT_ADC_75     267     // ~3.95 V
#define BATT_PERIOD_MS  1000    // measurement period while running
#define CRIT_SAMPLES    3       // consecutive critical readings (1 per
                                // period) before survival mode latches

// Thermal protection (when BATT_CAL): the PIC's internal temperature sensor
// is read at every battery measurement. RELATIVE measurement normalized by
// VBAT against a "cold" reference. Once the die has gained ~+50 degC, the
// white channels are capped at DERATE_DUTY (hysteresis ~+25 degC).
// The reference is hard-coded below, captured per chip with calibration.hex
// (TESTING.md phase 3), lamp cold at ~20 degC — immune to a hot battery
// insertion. It is strictly per-die: NEVER reuse these values on another
// lamp, capture its own.
// Setting BOTH to 0 selects the self-learning fallback instead: the
// reference converges toward the coldest state ever observed (a hot
// battery insertion self-corrects at the next cooldown). ~16 words more;
// fits at -Os, and build.sh compiles that variant too.
#define TS_REF_A0       84      // hard-coded cold reference (a = 255 - ts/4):
                                // bench-captured 2026-07, lamp at ~20 degC
#define TS_REF_M0       71      // battery reading / 4 at capture time
                                // (3.70 V -> ADC 287 -> 71)
#define DERATE_DUTY     100     // duty cap while overheating (~40%)

#if !TS_REF_A0 != !TS_REF_M0
#error TS_REF_A0 and TS_REF_M0 go together: capture both (calibration.hex, TESTING.md phase 3) or set both to 0 for self-learning.
#endif

// Button: press = low level (internal pull-up + button to GND)
#define BUTTON_PRESSED()    (PORTAbits.RA3 == 0)

// Lighting channels
#define CH_FLOOD        0       // wide angle: RA2 (PWM1) + RA4 (PWM3)
#define CH_SPOT         1       // spot: RA5 (PWM4) via LED2000
#define CH_RED          2       // red LED: RA0 (PWM2)
#define NB_CH           3

// Level tables, flattened to 1-D (flash: the 2-D tables wasted a column
// that was empty except for one row; the odd rows are special-cased in
// lamp_apply instead).
//
// Simple mode: wide-angle duties, then the spot as last level.
// Duties bench-calibrated against measured current at 3.7 V — the drive
// stage swallows short pulses, so current vs duty is strongly sub-linear
// at the bottom (duty 37 still drew ~0 A). Measured: 73->0.16 A,
// 146->0.62 A, 255->1.5 A full flood; spot 1.2 A. Targets are the
// manual's 50/200/400/800/1400 lm as fractions of the 1.5 A maximum.
// First level was 48: felt too bright by eye.
static const uint8_t SIMPLE_FLOOD[] = { 36, 82, 118, 176, 255 };
#define NB_SIMPLE       (sizeof(SIMPLE_FLOOD) + 1)  // + the spot (1.2 A)
#define SURVIVAL_DUTY   36      // = SIMPLE_FLOOD[0]: flood duty of every
                                // simple level once the battery is critical
#define SIMPLE_SPOT_IDX (NB_SIMPLE - 1)

// Hidden mode: steady red ~10 lm, red spot 100 lm, faint white, a second
// white (~7 mA), blink.
static const uint8_t CACHE_RED[] = { 26, 255 };
#define NB_CACHE        5
#define CACHE_WHITE_IDX 2       // faint white ~10 lm on the single RA4 LED
                                // only (flood_single): lowest possible white
                                // consumption, 15 mA measured incl. the PIC
                                // (PPK2) -> ~12 days on the 4900 mAh 21700
#define CACHE_WHITE_DUTY 12     // dialed by eye ON BATTERY: 2 and 5 showed
                                // pitch black (LED/driver threshold)
                                // Not compensated, so it fades with the
                                // battery: ~2 mA at 2.94 V (bench, 2026-12),
                                // barely usable but still light — a last-
                                // resort level that lasts days on a nearly
                                // empty cell. Deliberately left that way.
#define CACHE_WHITE2_IDX 3      // second white, still on the single RA4 LED
#define CACHE_WHITE2_DUTY 33    // 6.71 mA at 3.76 V for the whole lamp (bench,
                                // 2026-12; target was ~8 mA, kept as is).
                                // About 1.5 mA per duty count around here.
                                // Goes through comp_duty like simple level
                                // 1 (36)
#define CACHE_BLINK_IDX 4       // blinking red (driven by red_signals_update)

// --- Global state -------------------------------------------------------------

#define MODE_OFF    0
#define MODE_SIMPLE 1
#define MODE_CACHE  2

static volatile __bit tick_1ms;  // raised by the ISR every ~1 ms

static uint8_t  mode = MODE_OFF;
static uint8_t  idx_simple = 0;         // last simple level used
static uint8_t  idx_cache  = 0;

static uint8_t  duty_cur[NB_CH];        // duty applied per channel
static uint8_t  duty_tgt[NB_CH];        // ramp target per channel

static uint16_t off_flash = 0;          // red countdown: lock blip, or the
                                        // power-off confirmation (dark wait
                                        // included — the LED only lights for
                                        // the last OFF_FLASH_MS of it)
static uint8_t  test_flashes = 0;       // battery test: flashes left
static __bit    batt_low;
static __bit    flood_single;           // flood restricted to the RA4 LED
                                        // (hidden-mode faint white)

// Press sequence in progress (shared with sleep_if_idle: no sleep while a
// sequence is running, otherwise the counter would freeze during SLEEP and
// 5 presses spread over minutes would eventually turn the lamp on)
static uint16_t click_window = 0;
static uint8_t  click_count  = 0;
static __bit    btn_down;               // debounced button state (1 = pressed);
                                        // also blocks SLEEP until the release
                                        // is adopted (see sleep_if_idle)

// --- PWM ------------------------------------------------------------------

static void pwm_write(uint8_t ch, uint8_t duty)
{
    // 8-bit duty written to the high bits of the 10-bit register
    if (ch == CH_FLOOD) {       // the 3 wide-angle LEDs share the same duty
        PWM3DCH = duty;         // the single RA4 LED
        PWM1DCH = flood_single ? 0 : duty;  // the RA2 pair, off in
                                            // single-LED mode
    } else if (ch == CH_SPOT) {
        PWM4DCH = duty;
    } else {
        PWM2DCH = duty;
    }
}

// Immediate write (no ramp): for blinking and flashes
static void pwm_force(uint8_t ch, uint8_t duty)
{
    duty_cur[ch] = duty_tgt[ch] = duty;
    pwm_write(ch, duty);
}

static void pwm_init(void)
{
    PWM1DCH = 0; PWM2DCH = 0; PWM3DCH = 0; PWM4DCH = 0;
    PWM1DCL = 0; PWM2DCL = 0; PWM3DCL = 0; PWM4DCL = 0;

    // Timer2: 16 MHz/4, prescaler 1:16, PR2=255 -> 976 Hz PWM.
    // Postscaler 1:1 -> interrupt every period = ~1.024 ms tick.
    PR2 = 255;
    T2CON = 0b00000110;         // prescaler 1:16, TMR2 on
    PIR1bits.TMR2IF = 0;
    PIE1bits.TMR2IE = 1;

    PWM1CON = 0b11000000;       // PWMxEN + PWMxOE (same byte for all four)
    PWM2CON = 0b11000000;
    PWM3CON = 0b11000000;
    PWM4CON = 0b11000000;
}

// --- Interrupts ---------------------------------------------------------------

void __interrupt() isr(void)
{
    // Timer2 tick only. No enable-bit check (flash): TMR2IE is set once and
    // never cleared. The button's interrupt-on-change never vectors here:
    // sleep_if_idle arms it with GIE off, as a pure wake-up source.
    if (PIR1bits.TMR2IF) {
        PIR1bits.TMR2IF = 0;
        tick_1ms = true;
    }
}

// --- Battery ------------------------------------------------------------------

#if BATT_CAL
// Compensation factor x64: 64 = 1.0 at the 3.7 V nominal (floored there —
// above nominal the correction is the ADDITIVE comp_add instead), grows
// as the cell sags.
// Compensates the battery voltage sag for the direct-driven channels
// (wide angle, red) to keep brightness constant, like the stock firmware.
// The spot is NOT compensated: the LED2000 already regulates the LED
// current regardless of its input voltage.
static uint8_t comp64 = 64;
static uint8_t comp_add = 0;    // additive duty correction above nominal
                                // (+4 @ 4.2 V .. 0 @ 3.7 V, see batt_sample)

static __bit too_hot;           // thermal protection engaged
static __bit batt_crit;         // survival mode engaged (latched)
static __bit crit_alert;        // the flashes being played are the survival-
                                // mode alert (rapid), not a battery gauge
#if !TS_REF_M0
static uint8_t ts_a0 = 0;       // cold thermal reference (0 = not taken yet)
static uint8_t ts_m0 = 0;
#endif

// Every conversion is phase-locked to the PWM period: it starts exactly
// when TMR2 == ADC_PHASE (~680 us in). The 1 ms tick IS the period start,
// so sampling right away would always land ~100 us in — inside the flood
// ON pulse, reading VDD at its most sagged (PPK2-seen: comp turns
// pessimistic, runaway on soft supplies). At 170 the levels 1-3 pulses
// are over; level 4 and the spot (duty >= 176) are still ON, level 5
// always.
//
// The point of doing it HERE, for all conversions: the battery and the
// temperature readings must see the SAME load state, because temp_check
// compares them as a ratio so that VDD cancels out. They used to be taken
// ~250 us apart in one period: at level 4 and the spot the battery read
// landed in the ON pulse and the temperature read after it, so the sag
// read as a hotter die (5 % sag ~ +20 degC -> early derating).
//
// "==" and not ">=" on purpose: a conversion ends past ADC_PHASE, so the
// next one waits for the following period. One measurement = 3 conversions
// (throwaway, battery, temperature) = 3 periods, all at the same phase.
// Costs two skipped 1 ms ticks per second (0.2 % timing drift). The loop
// cannot miss the match: TMR2 advances every 16 instruction cycles, and
// the only interrupt fires at the period rollover.
#define ADC_PHASE       170

static uint16_t adc_convert(void)
{
    while (TMR2 != ADC_PHASE)
        ;
    ADCON0bits.GO_nDONE = 1;    // ~25 us conversion, blocking
    while (ADCON0bits.GO_nDONE)
        ;
    return ADRES;               // 16-bit ADRESH:ADRESL register
}

static uint16_t adc_read_fvr(void)
{
    uint16_t v;
    FVRCON = 0b10000001;        // FVR on, 1.024 V routed to the ADC
    while (!FVRCONbits.FVRRDY)
        ;
    __delay_us(15);             // channel acquisition time
    adc_convert();              // throwaway: the first conversion after a
                                // cold FVR enable reads low (reference not
                                // fully settled) — bench-seen as the power-on
                                // gauge flashing 4 on a 3.8 V battery
    v = adc_convert();
    FVRCON = 0;                 // FVR off (otherwise ~20 uA permanently)
    return v;
}

static uint16_t adc_read_temp(void)
{
    uint16_t v;
    FVRCON = 0b00100000;        // temperature sensor, LOW range (2 VT):
                                // high range needs VDD >= 3.6 V (DS table
                                // 14-1) and the battery goes below that
    ADCON0 = 0b01110101;        // channel 11101 = temperature indicator
    __delay_us(200);            // required acquisition time (DS 14.4);
                                // adc_convert then waits for ADC_PHASE of
                                // the next period
    v = adc_convert();
    ADCON0 = 0b01111101;        // back to the FVR channel
    FVRCON = 0;
    return v;
}

// Relative thermal monitoring, insensitive to battery voltage:
// (255 - ts/4) is proportional to 2VT x VBAT_adc, so we compare cross
// products against the cold reference (no division needed).
// Temperature rising -> 2VT drops -> smaller "now" product. The threshold
// in degC is unchanged by the low range (VT tempco is proportional); only
// the quantization coarsens (~5 degC/LSB, fine for a +50 degC threshold).
static void temp_check(uint8_t m)   // m = battery reading / 4
{
    uint8_t a = (uint8_t)(255 - (adc_read_temp() >> 2));

#if TS_REF_M0
    // Hard-coded calibrated reference: immune to hot battery insertions
    uint16_t p_ref = (uint16_t)TS_REF_A0 * m;
    uint16_t p_now = (uint16_t)a * TS_REF_M0;
#else
    if (ts_m0 == 0) {           // first measurement after battery insertion
        ts_a0 = a;
        ts_m0 = m;
        return;
    }

    uint16_t p_ref = (uint16_t)ts_a0 * m;
    uint16_t p_now = (uint16_t)a * ts_m0;

    if (p_now > p_ref) {        // colder than the reference: adopt it.
        ts_a0 = a;              // The reference converges toward the coldest
        ts_m0 = m;              // state ever seen -> a hot insertion
        return;                 // self-corrects at the next cooldown
    }
#endif

    uint16_t d = p_ref >> 3;                // one shared shift: >>4 = d>>1
    if (p_now < p_ref - d)                  // ~+50 degC vs cold
        too_hot = 1;
    else if (p_now > p_ref - (d >> 1))      // back below ~+25 degC
        too_hot = 0;
}

// The whole battery chain works on the ADC reading / 4 (8 bits, ~26 mV
// resolution): 8-bit arithmetic saves flash.
#define B4(x)   ((uint8_t)((x) >> 2))

// Measures the battery; updates the warning, the compensation and the
// thermal protection. Reminder: the reading RISES as the voltage DROPS.
static uint8_t batt_sample(void)
{
    // Hysteresis on the reading: a new value is adopted only if it differs
    // from the held one by 2 steps or more. Without it, a battery sitting
    // on the edge between two ADC steps (26 mV each) flips the reading at
    // random from one 1 s sample to the next, and the compensation follows
    // by one duty count — seen in the field as levels 1-2 twitching every
    // second or two (one count is ~10-20 % of level 1's useful pulse, the
    // drive stage swallowing the rest). Real discharge still gets through,
    // at worst one step (26 mV) late. The thermal ratio takes the raw
    // reading: it must match the temperature sample taken with it.
    static uint8_t v4 = 0;      // held reading (0 = none yet: the first
                                // sample is always adopted)
    uint8_t raw = B4(adc_read_fvr());
    temp_check(raw);
    if ((uint8_t)(raw - v4 + 1) > 2)    // i.e. |raw - v4| >= 2
        v4 = raw;

    batt_low = (v4 > B4(BATT_ADC_LOW));

    // Survival mode needs CRIT_SAMPLES critical readings in a row (~3 s):
    // a single glitched sample must not dim the lamp for the rest of the
    // outing. Any non-critical reading restarts the count.
    static uint8_t crit_n = 0;
    if (v4 <= B4(BATT_ADC_CRIT)) {
        crit_n = 0;
    } else if (!batt_crit && ++crit_n >= CRIT_SAMPLES) {
        batt_crit = 1;          // latched while the lamp is on
        if (mode != MODE_OFF) { // announce it: 3 rapid red flashes
            crit_alert = 1;
            test_flashes = 3;
        }
    }
    if (mode == MODE_OFF && v4 <= B4(BATT_ADC_25))
        batt_crit = 0;          // Cleared only by a healthy reading taken
                                // with the lamp OFF (unloaded: a drained
                                // cell does not rebound to 3.65 V). Covers
                                // a quick battery swap, which does not
                                // reset the chip. Never cleared while on:
                                // survival mode unloads the cell, so it
                                // would bounce back and oscillate.

    // comp = VBAT_nom / VBAT = adc / ADC_NOM (proportional, x64).
    // Division replaced by a multiply with the precomputed reciprocal
    // (the division library does not fit in flash).
    // COMP_K <= 257 required (i.e. BATT_ADC_NOM >= 255) to stay in 16 bits.
    #define COMP_K ((65536UL + BATT_ADC_NOM / 2) / BATT_ADC_NOM)
    // Above nominal the correction is ADDITIVE (comp_add, +4 duty @ 4.2 V
    // tapering to 0 @ 3.7 V) and the factor is floored at 1.0x — a
    // multiplicative dim was tried 2026-07-27 and reverted on PPK2
    // evidence (see comp_duty). No sanity clamps: an ADC misread low is
    // bounded by the additive form (max +32 duty — brighter, never dark,
    // gone at the next 1 s sample); a misread high would need VBAT < 1.9 V
    // where the brown-out reset holds the chip anyway (and comp_duty
    // saturates at 255 regardless).
    uint8_t c = (uint8_t)((v4 * (uint16_t)COMP_K) >> 8);    // max 229, fits
    comp_add = 0;
    if (c < 64) {
        comp_add = ((uint8_t)(64 - c)) >> 1;
        c = 64;
    }
    comp64 = c;
    return v4;
}
#endif

// Battery-compensated duty (direct-driven channels only).
// Policy fitted to PPK2 sweeps (2026-07), NOT to the 1/VBAT model — the
// drive stage swallows the head of every pulse, less so as VBAT falls, so
// at fixed duty the low levels BRIGHTEN as the cell discharges (level 1:
// 26 mA @ 4.2 V, 35 mA @ 3.7 V, 35 mA @ 3.3 V) and the classical boost
// only overshot them (53 mA @ 3.3 V). Hence:
//  - above nominal: ADDITIVE inverted correction, +(64-comp64)/2 counts
//    (+4 @ 4.2 V, 0 @ 3.7 V) — restores level 1 to ~35 mA on a fresh
//    cell, tapers L2-L4's milder droop, saturates harmlessly at L5;
//  - below nominal: multiplicative boost for the high duties only, which
//    behave classically; low duties ride the natural self-compensation.
static uint8_t comp_duty(uint8_t d)
{
#if BATT_CAL
    if (d < 224)                // additive part (0 below nominal); the guard
        d += comp_add;          // keeps near-full duties from wrapping —
                                // they have nothing left to gain anyway.
                                // 224 = 256 - 32, the worst-case comp_add
                                // on an ADC misread (normally <= 4): a
                                // guard of 252 let 224..251 wrap to dark
    if (d < 64)                 // low duty below nominal: leave alone
        return d;
    uint16_t v = ((uint16_t)d * comp64) >> 6;   // high duty: classical
                                                // boost (x1.0 above nominal)
    return (v > 255) ? 255 : (uint8_t)v;
#else
    return d;
#endif
}

// --- Lamp logic ---------------------------------------------------------------

// Recomputes the ramp targets (callable at any time: the battery
// compensation relies on it once per second, the ramp smooths the rest)
static void lamp_apply(void)
{
    duty_tgt[CH_FLOOD] = 0;
    duty_tgt[CH_SPOT]  = 0;
    duty_tgt[CH_RED]   = 0;
    flood_single = 0;

    if (mode == MODE_SIMPLE) {
#if BATT_CAL
        // Critical battery: survival mode — every simple level, the spot
        // included, becomes the lowest flood level (bench-verified visible;
        // the former cap of duty 9 was below the drive stage's threshold,
        // and the spot level went fully dark). Uncompensated: comp_duty is
        // identity for a low duty below nominal.
        // Same while a battery gauge plays in simple mode (on demand, 3
        // clicks): the red flashes would drown in a bright beam, and the
        // lamp never goes dark.
        if (batt_crit || test_flashes)
            duty_tgt[CH_FLOOD] = SURVIVAL_DUTY;
        else
#endif
        if (idx_simple == SIMPLE_SPOT_IDX)
            duty_tgt[CH_SPOT] = 200;        // LED2000: not compensated.
                                            // Capped below 100%: at 255 on a
                                            // charged cell the driver is in
                                            // dropout and the LED current
                                            // climbs as the junction heats
                                            // (1.6->1.73 A bench), fading the
                                            // beam yellow->grey in ~5 s. 78%
                                            // duty sheds ~20% power for ~8%
                                            // light and keeps the color stable
        else
            duty_tgt[CH_FLOOD] = comp_duty(SIMPLE_FLOOD[idx_simple]);
    } else if (mode == MODE_CACHE) {
        if (idx_cache == CACHE_WHITE_IDX) {
            flood_single = 1;               // faint white: RA4 LED only.
            duty_tgt[CH_FLOOD] = CACHE_WHITE_DUTY;  // < 64 -> comp_duty is
                                                    // identity: skip the call
        } else if (idx_cache == CACHE_WHITE2_IDX) {
            flood_single = 1;               // second white, same single LED
            duty_tgt[CH_FLOOD] = comp_duty(CACHE_WHITE2_DUTY);
        } else if (idx_cache != CACHE_BLINK_IDX) {
            duty_tgt[CH_RED] = comp_duty(CACHE_RED[idx_cache]);
        }                                   // blink level: red by sig 3
#if BATT_CAL
        else if (batt_crit)                 // ...except in survival mode:
            duty_tgt[CH_RED] = 26;          // full-power blinking is off,
#endif                                      // steady dim red instead
    }

#if BATT_CAL
    // Overheating: cap the white channels (the spot heats the same alu
    // block, so it is capped too; the red one is negligible, left intact)
    if (too_hot) {
        if (duty_tgt[CH_FLOOD] > DERATE_DUTY) duty_tgt[CH_FLOOD] = DERATE_DUTY;
        if (duty_tgt[CH_SPOT]  > DERATE_DUTY) duty_tgt[CH_SPOT]  = DERATE_DUTY;
    }

    // Critical battery, hidden mode: the red spot drops to the steady
    // red level (literal: cheaper than an indexed flash read on this
    // core). The faint white is already minimal; simple mode is handled
    // above.
    if (batt_crit && duty_tgt[CH_RED] > 26)
        duty_tgt[CH_RED] = 26;
#endif
}

static void lamp_off(void)
{
    mode = MODE_OFF;
    test_flashes = 0;           // cancels a battery test in progress
    lamp_apply();
    off_flash = OFF_FLASH_DELAY + OFF_FLASH_MS; // confirmation flash after
                                // an all-dark wait, all in one countdown
                                // (sig 2 lights only the last OFF_FLASH_MS)
}

#if BATT_CAL
// Battery test: 1 to 4 red flashes depending on charge (cf. manual).
// Low reading = high voltage = charged battery -> more flashes.
// Played at battery insertion (POR), when entering hidden mode and on
// demand (3 clicks while on). In survival mode the answer is the alert
// instead — 3 rapid flashes: a single slow flash would read as an
// ordinary "under 25 %", and rapid flashes always mean survival mode.
static void batt_test_start(void)
{
    uint8_t v4 = batt_sample();
    crit_alert = 0;             // a gauge, at the normal cadence
    test_flashes = 1;
    if (v4 <= B4(BATT_ADC_25)) test_flashes++;
    if (v4 <= B4(BATT_ADC_50)) test_flashes++;
    if (v4 <= B4(BATT_ADC_75)) test_flashes++;
    if (batt_crit) {
        crit_alert = 1;
        test_flashes = 3;
    }
}
#endif

static void mode_cache_enter(void)
{
#if BATT_CAL
    batt_test_start();          // first, while still MODE_OFF: the sample
                                // can clear batt_crit (see batt_sample)
#endif
    mode = MODE_CACHE;
    idx_cache = 0;
    lamp_apply();
}

#if BATT_CAL
static void batt_update(void)   // called every 1 ms (only runs while awake,
{                               // so effectively only when the lamp is used)
    static uint8_t p1 = 0, p4 = 0;      // 256 ms x 4 = 1.024 s period:
                                        // two 8-bit counters are smaller
                                        // than one 16-bit compare vs 1000
    if (++p1 == 0 && ++p4 >= 4) {
        p4 = 0;
        batt_sample();
        if (test_flashes == 0)  // re-apply the compensated targets
            lamp_apply();       // (not during the battery test)
    }
}
#endif

static void ramp_update(void)   // called every 1 ms: ~255 ms full-scale ramp
{
    for (uint8_t ch = 0; ch < NB_CH; ch++) {
        if (duty_cur[ch] < duty_tgt[ch])
            pwm_write(ch, ++duty_cur[ch]);
        else if (duty_cur[ch] > duty_tgt[ch])
            pwm_write(ch, --duty_cur[ch]);
    }
}

// Red LED signaling, takes priority over the ramp:
// battery test, survival-mode alert, power-off flash, blinking red,
// low-battery warning.
// The counter t is reset whenever the active signal changes.
static void red_signals_update(void)    // called every 1 ms
{
    static uint16_t t = 0;
    static uint8_t  last_sig = 0;
    uint8_t sig;

    if (test_flashes > 0)                                   sig = 1;
    else if (off_flash > 0)                                 sig = 2;
    else if (mode == MODE_CACHE && idx_cache == CACHE_BLINK_IDX
#if BATT_CAL
             && !batt_crit        // no blinking in survival mode: the
#endif                           // level becomes the steady dim red
            )                                               sig = 3;
    else if (mode == MODE_SIMPLE && batt_low)               sig = 4;
    else                                                    sig = 0;

    if (sig != last_sig) {
        last_sig = sig;
        t = 0;
    }

    switch (sig) {
    case 1:     // battery test: 1 to 4 flashes (insertion, hidden-mode
                // entry, or on demand). Full red in simple mode, where
                // it must show next to the white beam. The survival-mode
                // alert (crit_alert) rides the same code with 3 flashes
                // at a rapid cadence, unlike any other signal.
    case 3: {   // blinking red — same cadence, shared code; the test is
                // discreet like the blips, the blinking red stays full on
                // (it is a lighting mode)
        uint8_t half = BLINK_MS;
#if BATT_CAL
        if (sig == 1 && crit_alert)
            half = ALERT_MS;
#endif
        pwm_force(CH_RED, (t >= half) ? 0 :
                  (sig == 1 && mode != MODE_SIMPLE) ? BLIP_DUTY : 255);
        if (++t >= (uint16_t)(half << 1)) {
            t = 0;
            if (sig == 1 && --test_flashes == 0) {
#if BATT_CAL
                crit_alert = 0;
#endif
                lamp_apply();   // done: back to the level's own red
            }
        }
        break;
    }
    case 2:     // lock blip / power-off confirmation. Dark while the
                // countdown exceeds OFF_FLASH_MS (the off-wait; forcing 0
                // also clears a stale forced duty, e.g. arriving from the
                // blinking red mid-flash), lit for the last OFF_FLASH_MS.
                // A press meanwhile reloads off_flash with a lock blip.
        off_flash--;
        pwm_force(CH_RED, (off_flash > 0 && off_flash <= OFF_FLASH_MS)
                              ? BLIP_DUTY : 0);
        break;
    case 4:     // low battery: 100 ms flash every 2 s; every 10 s once
                // in survival mode (the dimmed white already says
                // "critical" — the slow flash tells it apart from "low")
        pwm_force(CH_RED, (t < 100) ? 75 : 0);
#if BATT_CAL
        if (++t >= (batt_crit ? LOWBATT_CRIT_MS : LOWBATT_MS))
#else
        if (++t >= LOWBATT_MS)
#endif
            t = 0;
        break;
    default:
        break;
    }
}

// --- Button -------------------------------------------------------------------

// One level step, cyclic both ways: 1 pending click = up, 2 = down
// (down = +n-1 then fold back, avoids signed math and modulo)
static uint8_t step_idx(uint8_t i, uint8_t n)
{
    i += (click_count == 1) ? 1 : (uint8_t)(n - 1);
    if (i >= n) i -= n;
    return i;
}

static void button_update(void)     // called every 1 ms
{
    static uint8_t  debounce_cnt = 0;
    static uint16_t press_ms     = 0;
    static __bit    long_done;

    bool raw = BUTTON_PRESSED();

    // Debounce: the state must be stable for DEBOUNCE_MS before adoption
    if (raw != btn_down) {
        if (++debounce_cnt >= DEBOUNCE_MS) {
            btn_down = raw;
            debounce_cnt = 0;

            if (btn_down) {             // press edge
                press_ms = 0;
                long_done = false;
                if (mode == MODE_OFF)       // lock blip, on press-down: merges
                    off_flash = LOCK_BLIP_MS;   // with the wake blip (one
                                                // single flash, no double)
            } else if (!long_done) {        // release = one more click
                click_count++;
                click_window = CLICK_WINDOW_MS;
                if (mode == MODE_OFF) {
                    // Unlock: ON_CLICKS rapid presses
                    // (the lock blip fires on the press edge, above)
                    if (click_count >= ON_CLICKS) {
                        click_count = 0;
                        click_window = 0;
                        test_flashes = 0;       // cut the power-on test short
#if BATT_CAL
                        batt_sample();          // fresh compensation; taken
                                                // while still MODE_OFF so it
                                                // can clear batt_crit
#endif
                        mode = MODE_SIMPLE;     // at the last level used
                        lamp_apply();
                    }
                } else {
                    test_flashes = 0;   // a click cuts a battery test short
                }
                // While on, the level change is deferred to the window
                // expiry below: 1 click = level up, 2 = level down,
                // 3+ = battery gauge
            }
        }
    } else {
        debounce_cnt = 0;
    }

    // Click window expired. While off: unlock sequence aborted. While on:
    // execute the pending clicks — 1 = level up (cyclic), 2 = level down,
    // 3 or more = battery gauge on demand (when calibrated): 1 to 4 red
    // flashes, sampled under the current load, so a bright level reads a
    // little lower than the same cell at rest.
    if (click_window > 0 && --click_window == 0) {
        if (click_count > 0 && mode != MODE_OFF) {
#if BATT_CAL
            if (click_count >= 3)
                batt_test_start();
            else
#endif
            if (mode == MODE_SIMPLE)
                idx_simple = step_idx(idx_simple, NB_SIMPLE);
            else
                idx_cache  = step_idx(idx_cache, NB_CACHE);
            lamp_apply();
        }
        click_count = 0;
    }

    // Long press: turn off when on, hidden mode when off
    if (btn_down && !long_done) {
        if (++press_ms >= LONG_PRESS_MS) {
            long_done = true;
            click_count = 0;
            click_window = 0;
            if (mode == MODE_OFF)
                mode_cache_enter();
            else
                lamp_off();
        }
    }
}

// Lamp off, ramps done, no signaling nor press sequence in progress,
// button released -> deep sleep. "Released" means BOTH the raw pin and the
// debounced state: sleeping on the raw pin alone froze btn_down/press_ms/
// long_done mid-press when a 0.4-1 s press was released (the chip slept
// before the 40 ms release debounce), so press time accumulated across
// sleeps — two short bumps hours apart added up to a long press.
// Woken by interrupt-on-change (falling edge on RA3).
static void sleep_if_idle(void)
{
    if (mode != MODE_OFF || (off_flash | test_flashes) != 0 ||
        click_window > 0 ||
        (duty_cur[CH_FLOOD] | duty_cur[CH_SPOT] | duty_cur[CH_RED]) != 0 ||
        BUTTON_PRESSED() || btn_down)
        return;

#if SLEEP_ENABLE
    // PWM duties are double-buffered: a write is only latched into the
    // active register on the next Timer2 period rollover (~1 ms). Sleeping
    // before that rollover freezes Timer2 with the PREVIOUS duty active —
    // bench-seen as the red LED stuck full on after the off-confirmation
    // flash. Wait one tick so the final zero duty is latched.
    tick_1ms = false;
    while (!tick_1ms)
        ;
    tick_1ms = false;

    WDTCONbits.SWDTEN = 0;      // watchdog off: it would wake us every 2 s
    IOCANbits.IOCAN3 = 1;       // wake on RA3 falling edge
    // Race-free sleep entry. With GIE off the IOC flag is never consumed
    // by the ISR; a flag raised with IOCIE set makes SLEEP fall through
    // (or wakes it) and execution simply continues. Sequence: arm, clear
    // the flag, THEN re-read the pin — a press during the tick wait above
    // made its falling edge before the arming and would never wake us
    // (chip asleep with the button held, press lost); a press after the
    // clear sets the flag, so SLEEP cannot swallow it.
    INTCONbits.GIE = 0;
    IOCAF = 0;                  // (also clears the read-only IOCIF)
    INTCONbits.IOCIE = 1;
    if (!BUTTON_PRESSED())
        SLEEP();                // (no NOP needed after it: with GIE off
                                // nothing vectors on wake)
    INTCONbits.IOCIE = 0;       // back awake: TMR2 tick mode again
    IOCANbits.IOCAN3 = 0;       // (a leftover IOCAF is harmless: cleared
    INTCONbits.GIE = 1;         // before the next arming)
    WDTCONbits.SWDTEN = 1;      // watchdog re-armed
    // Awake-hold after the wake, load-bearing: without it the loop re-arms
    // SLEEP within microseconds, a bouncing RA3 reads "released" and the
    // chip ping-pongs in and out of sleep on the bounce edges, losing
    // presses (bench-verified). Reusing the click window keeps the hold
    // INVISIBLE: the lock blip fires only on the debounced press edge, so
    // a bouncy press that delays debounce adoption cannot double-blip.
    click_window = CLICK_WINDOW_MS;
#endif
}

// --- Entry point --------------------------------------------------------------

void main(void)
{
    OSCCONbits.IRCF = 0b1111;   // HFINTOSC 16 MHz
    VREGCONbits.VREGPM = 1;     // low-power sleep regulator mode:
                                // ~0.3 uA in SLEEP instead of ~11 uA

    ANSELA = 0b00000010;        // RA1 not wired: analog mode = digital
                                // input buffer off (no drain if floating)
    LATA = 0;
    TRISA = 0b00001010;         // RA1 + RA3 as inputs, the rest as outputs
    WPUAbits.WPUA3 = 1;         // internal pull-up on the button
    OPTION_REGbits.nWPUEN = 0;  // weak pull-ups globally enabled

    // ADC: channel = internal FVR (pin-less battery sensing), right
    // justified, Fosc/32 (TAD = 2 us), reference = VDD (= VBAT)
    ADCON1 = 0b10100000;
    ADCON0 = 0b01111101;        // CHS = 11111 (FVR), ADON

    pwm_init();

    WDTCON = 0b00010111;        // watchdog: 2 s period, armed (SWDTEN=1).
                                // Kicked on every tick; a firmware hang
                                // resets the chip instead of freezing it.

    INTCONbits.PEIE = 1;
    INTCONbits.GIE = 1;

#if BATT_CAL
    batt_test_start();          // battery gauge at insertion; also takes
                                // the cold thermal reference right away
#endif

    while (1) {
        if (tick_1ms) {
            tick_1ms = false;
            CLRWDT();
            button_update();
#if BATT_CAL
            batt_update();
#endif
            red_signals_update();
            ramp_update();
        }
        sleep_if_idle();
    }
}
