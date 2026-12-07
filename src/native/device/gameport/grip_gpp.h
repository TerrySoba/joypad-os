// grip_gpp.h - Gravis GamePad Pro (GrIP) packet encoder
//
// The pad sends this 24-bit packet back to back, bit 0 first, without ever
// being polled. 1 = line high = pressed:
//
//    0 Select   1 Start    2 R1       3 Blue     4 (0)      5 L1
//    6 Green    7 Yellow   8 Red      9 (0)     10 L2      11 R2
//   12 Up      13 Down    14 (0)     15 Right   16 Left    17..23 0111110
//
// Shoulder names follow the Gravis Windows driver, as its diagnostics showed
// them on real hardware. Linux grip.c names them the other way round (bit 2
// TR2, 5 TL2, 10 TL, 11 TR).
//
// The fixed zeros keep button data from ever containing five 1s in a row, so
// the host can find the 0111110 tag no matter where it starts listening.
//
// No SDK dependencies: host-tested by tests/gameport_grip.

#ifndef GRIP_GPP_H
#define GRIP_GPP_H

#include <stdint.h>
#include "core/buttons.h"

#define GRIP_GPP_BITS       24
#define GRIP_GPP_TAG        0x7C0000u   // bits 18..22 set, 17 and 23 clear

// References disagree on these two: GRiP-duino (labelled from a real pad) has
// Select first, Linux grip.c has Start first. Swap them if your driver shows
// Start and Select reversed.
#ifndef GRIP_GPP_BIT_SELECT
#define GRIP_GPP_BIT_SELECT 0
#endif
#ifndef GRIP_GPP_BIT_START
#define GRIP_GPP_BIT_START  1
#endif

// Stick position (0..255) beyond which the digital direction is pressed
#define GRIP_GPP_AXIS_LOW   64
#define GRIP_GPP_AXIS_HIGH  192

// buttons: JP_BUTTON_*. x/y: 0..255, 0 = left/up (D-pad already merged in).
// Face buttons are matched by position: Square = Red (left), Cross = Yellow
// (bottom), Circle = Green (right), Triangle = Blue (top).
static inline uint32_t grip_gpp_encode(uint32_t buttons, uint8_t x, uint8_t y)
{
    static const struct { uint32_t button; uint8_t bit; } map[] = {
        { JP_BUTTON_S1, GRIP_GPP_BIT_SELECT },
        { JP_BUTTON_S2, GRIP_GPP_BIT_START },
        { JP_BUTTON_R1, 2 },
        { JP_BUTTON_B4, 3 },    // Blue
        { JP_BUTTON_L1, 5 },
        { JP_BUTTON_B2, 6 },    // Green
        { JP_BUTTON_B1, 7 },    // Yellow
        { JP_BUTTON_B3, 8 },    // Red
        { JP_BUTTON_L2, 10 },
        { JP_BUTTON_R2, 11 },
    };

    uint32_t packet = GRIP_GPP_TAG;
    for (unsigned i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (buttons & map[i].button) packet |= 1u << map[i].bit;
    }

    if (y < GRIP_GPP_AXIS_LOW)       packet |= 1u << 12;
    else if (y > GRIP_GPP_AXIS_HIGH) packet |= 1u << 13;
    if (x > GRIP_GPP_AXIS_HIGH)      packet |= 1u << 15;
    else if (x < GRIP_GPP_AXIS_LOW)  packet |= 1u << 16;

    return packet;
}

#endif // GRIP_GPP_H
