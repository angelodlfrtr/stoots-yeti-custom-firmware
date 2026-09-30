/*
 * THROWAWAY CALIBRATION FIRMWARE for the Stoots Yeti (PIC12F1501).
 *
 * Copyright (C) 2026 The stoots-yeti-custom-firmware contributors — GPL-3.0-or-later, NO WARRANTY
 * (see the LICENSE file). Unofficial, not affiliated with Stoots Concept.
 *
 * NOT part of the MPLAB project — build it with ./build.sh and flash it
 * temporarily to read the calibration values without a debugger, then
 * reflash the real firmware (main.c).
 *
 * It blinks numbers on the red LED (RA0), digit by digit:
 *   - each digit = that many slow flashes (350 ms)
 *   - zero       = one very short flicker (60 ms)
 *   - digits separated by a 1 s pause, numbers end with a long pause
 *
 * Usage (white LEDs stay off the whole time):
 *   - power-up      : blinks the raw battery ADC reading (3 digits),
 *                     e.g. 2 flashes .. 8 flashes .. 3 flashes = 283
 *   - short press   : blinks the battery ADC reading again
 *   - long press    : blinks the thermal value "a" (3 digits, 0..255)
 *   - idle          : tiny heartbeat blip every 2 s
 *
 * What to write down (see main.c defines):
 *   - battery ADC at a known lamp supply voltage -> rescale BATT_ADC_NOM,
 *     BATT_ADC_LOW/CRIT/25/50/75 by (measured / theoretical) ratio
 *   - with the lamp COLD (~20 degC): a -> TS_REF_A0,
 *     and m = battery ADC / 4 (rounded down) -> TS_REF_M0
 */

// CONFIG1 — same critical settings as the real firmware
#pragma config FOSC = INTOSC
#pragma config WDTE = OFF
#pragma config PWRTE = ON
#pragma config MCLRE = OFF
#pragma config CP = OFF
#pragma config BOREN = NSLEEP
#pragma config CLKOUTEN = OFF

// CONFIG2
#pragma config WRT = OFF
#pragma config STVREN = ON
#pragma config BORV = LO
#pragma config LPBOR = OFF
#pragma config LVP = OFF

#include <xc.h>
#include <stdint.h>
#include <stdbool.h>

#define _XTAL_FREQ      16000000UL

#define RED             LATAbits.LATA0
#define BUTTON_PRESSED() (PORTAbits.RA3 == 0)

// --- ADC (identical configuration to the real firmware) -----------------------

static uint16_t adc_convert(void)
{
    ADCON0bits.GO_nDONE = 1;
    while (ADCON0bits.GO_nDONE)
        ;
    return (uint16_t)((ADRESH << 8) | ADRESL);
}

static uint16_t adc_read_fvr(void)
{
    uint16_t v;
    FVRCON = 0b10000001;        // FVR on, 1.024 V to the ADC
    while (!FVRCONbits.FVRRDY)
        ;
    __delay_us(15);
    ADCON0 = 0b01111101;        // channel = FVR
    __delay_us(15);
    v = adc_convert();
    FVRCON = 0;
    return v;
}

static uint16_t adc_read_temp(void)
{
    uint16_t v;
    FVRCON = 0b00100000;        // temperature sensor, LOW range (2 VT)
    ADCON0 = 0b01110101;        // channel = temperature indicator
    __delay_us(200);            // required acquisition time
    v = adc_convert();
    FVRCON = 0;
    return v;
}

// --- Red LED number display ----------------------------------------------------

static void blink_digit(uint8_t d)
{
    if (d == 0) {               // zero = one short flicker
        RED = 1; __delay_ms(60);
        RED = 0;
    } else {
        while (d--) {
            RED = 1; __delay_ms(350);
            RED = 0; __delay_ms(350);
        }
    }
    __delay_ms(1000);           // digit separator
}

static void blink_number(uint16_t n)    // 3 digits, 0..999
{
    __delay_ms(1500);
    blink_digit((uint8_t)(n / 100));
    blink_digit((uint8_t)((n / 10) % 10));
    blink_digit((uint8_t)(n % 10));
    __delay_ms(1500);           // end-of-number pause
}

// --- Entry point ----------------------------------------------------------------

void main(void)
{
    OSCCONbits.IRCF = 0b1111;   // 16 MHz

    ANSELA = 0b00000010;
    LATA = 0;
    TRISA = 0b00001010;         // RA0 output (red LED), RA3 input (button)
    WPUAbits.WPUA3 = 1;
    OPTION_REGbits.nWPUEN = 0;

    ADCON1 = 0b10100000;        // right justified, Fosc/32, ref = VDD

    blink_number(adc_read_fvr());   // hands-free first reading at power-up

    while (1) {
        // Idle heartbeat so you know the calibration firmware is running
        uint8_t idle;
        for (idle = 0; idle < 200; idle++) {    // ~2 s, polls the button
            if (BUTTON_PRESSED())
                break;
            __delay_ms(10);
        }
        if (idle >= 200) {
            RED = 1; __delay_ms(15);
            RED = 0;
            continue;
        }

        // Button pressed: short press = battery ADC, long press = thermal a
        uint16_t held = 0;
        __delay_ms(30);                         // debounce
        while (BUTTON_PRESSED() && held < 600) {
            __delay_ms(10);
            held += 10;
        }
        if (held >= 600) {
            // thermal value a = 255 - ts/4 (write down as TS_REF_A0;
            // TS_REF_M0 = battery ADC / 4, computed on paper)
            blink_number((uint8_t)(255 - (adc_read_temp() >> 2)));
            while (BUTTON_PRESSED())            // wait for release
                ;
        } else {
            blink_number(adc_read_fvr());
        }
    }
}
