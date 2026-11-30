// grip_xt.h - Gravis Xterminator Digital (GrIP) packet encoder
//
// The pad repeats four 20-bit packets, each sent MSB first:
//
//   [19:18] packet number   [17:4] 14 data bits   [3:0] CRC-4
//
//   Packet  data bits 13..8    data bits 7..2     rest
//   0       Y (high = up)      X (high = right)   1..0 unused
//   1       right flipper      left flipper       1..0 unused
//   2       throttle           7..4 hat 2, 3..0 hat 1 (up/down/right/left)
//   3       13..3 buttons                         2..0 see GRIP_XT_ID
//
// There is no model number. The Gravis Windows 9x driver (Xperience 4.4)
// identifies the other pads by impossible hat 2 directions (up+down), and
// treats everything else as an Xterminator Digital. So hat 2 must never
// report up and down together. The same driver only accepts the 8 real
// directions on hat 1, so neither hat ever sends opposites here.
//
// No SDK dependencies: host-tested by tests/gameport_grip.

#ifndef GRIP_XT_H
#define GRIP_XT_H

#include <stdint.h>
#include <stdbool.h>
#include "core/buttons.h"

#define GRIP_XT_PACKETS       4
#define GRIP_XT_PACKET_BITS   20

// Linux takes the pad for a BlackHawk if these three bits are all 0. The
// Windows driver ignores them, and what a real pad sends isn't known.
#define GRIP_XT_ID            0x7u

// The pad has a throttle wheel but the controller has nothing that stays put,
// so the throttle (0..63) is fixed at its center.
#ifndef GRIP_XT_THROTTLE
#define GRIP_XT_THROTTLE      32u
#endif

// X/Y travel either side of the center (32), so 28 sends 4..60. Keep this below
// 31: with the whole 0..63 field, the Gravis driver on a Windows 98 PC snapped
// the axis to center at full left and full up. 4..60 fixed that on the same PC;
// why the driver does it isn't known. Real pads don't use the whole field either
// (Linux expects about 14..52 from an Xterminator, and a BlackHawk decoder uses
// 4..60). The driver learns the range and stretches it, so full travel should
// still reach the ends. If an axis still snaps at the edge, try 19 (13..51).
#ifndef GRIP_XT_STICK_RANGE
#define GRIP_XT_STICK_RANGE   28
#endif

// Right stick position (0..255) beyond which a hat 2 direction is pressed
#define GRIP_XT_HAT_LOW       64
#define GRIP_XT_HAT_HIGH      192

#define GRIP_XT_HAT_LEFT      0x1u
#define GRIP_XT_HAT_RIGHT     0x2u
#define GRIP_XT_HAT_DOWN      0x4u
#define GRIP_XT_HAT_UP        0x8u

typedef struct {
    uint32_t buttons;     // JP_BUTTON_*
    uint8_t lx, ly;       // 0..255, 0 = left/up (without the D-pad merged in)
    uint8_t rx, ry;
    uint8_t l2, r2;       // 0 = released
} grip_xt_input_t;

// Stick position (0..255, center 128) -> 32 -/+ GRIP_XT_STICK_RANGE, rounded.
static inline uint32_t grip_xt_axis(uint8_t v)
{
    const int d = (int)v - 128;
    const int span = d < 0 ? 128 : 127;
    const int mag = ((d < 0 ? -d : d) * GRIP_XT_STICK_RANGE + span / 2) / span;
    return (uint32_t)(d < 0 ? 32 - mag : 32 + mag);
}

// CRC-4 (polynomial x^4 + x^2 + x + 1) over the packet number and data bits.
static inline uint32_t grip_xt_packet(uint32_t number, uint32_t data)
{
    const uint32_t packet = ((number & 3u) << 18) | ((data & 0x3FFFu) << 4);
    uint32_t rem = packet;
    for (int bit = GRIP_XT_PACKET_BITS - 1; bit >= 4; bit--) {
        if (rem & (1u << bit)) rem ^= 0x17u << (bit - 4);
    }
    return packet | rem;
}

// Opposite directions cancel out.
static inline uint32_t grip_xt_hat(bool up, bool down, bool left, bool right)
{
    uint32_t hat = 0;
    if (up != down)    hat |= up ? GRIP_XT_HAT_UP : GRIP_XT_HAT_DOWN;
    if (left != right) hat |= left ? GRIP_XT_HAT_LEFT : GRIP_XT_HAT_RIGHT;
    return hat;
}

static inline void grip_xt_encode(const grip_xt_input_t* in,
                                  uint32_t packets[GRIP_XT_PACKETS])
{
    // Entry n is Windows button n + 1. bit is its position in the 11-bit
    // button field, which the driver numbers out of order.
    static const struct { uint32_t button; uint8_t bit; } map[11] = {
        { JP_BUTTON_B1, 2 },                    //  1 (A)  Cross
        { JP_BUTTON_B2, 3 },                    //  2 (B)  Circle
        { JP_BUTTON_B3, 4 },                    //  3 (C)  Square
        { JP_BUTTON_B4, 5 },                    //  4 (X)  Triangle
        { JP_BUTTON_L1, 6 },                    //  5 (Y)
        { JP_BUTTON_R1, 7 },                    //  6 (Z)
        { JP_BUTTON_L3, 1 },                    //  7
        { JP_BUTTON_R3, 0 },                    //  8
        { JP_BUTTON_S1, 8 },                    //  9      Create
        { JP_BUTTON_S2, 10 },                   // 10      Options
        { JP_BUTTON_A1 | JP_BUTTON_A2, 9 },     // 11      PS or touchpad
    };

    uint32_t buttons = 0;
    for (unsigned i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (in->buttons & map[i].button) buttons |= 1u << map[i].bit;
    }

    const uint32_t hat1 = grip_xt_hat(in->buttons & JP_BUTTON_DU, in->buttons & JP_BUTTON_DD,
                                      in->buttons & JP_BUTTON_DL, in->buttons & JP_BUTTON_DR);
    const uint32_t hat2 = grip_xt_hat(in->ry < GRIP_XT_HAT_LOW, in->ry > GRIP_XT_HAT_HIGH,
                                      in->rx < GRIP_XT_HAT_LOW, in->rx > GRIP_XT_HAT_HIGH);

    const uint32_t x = grip_xt_axis(in->lx);
    const uint32_t y = 64u - grip_xt_axis(in->ly);      // high = up, center stays 32

    packets[0] = grip_xt_packet(0, (y << 8) | (x << 2));
    packets[1] = grip_xt_packet(1, ((uint32_t)(in->r2 >> 2) << 8) | ((uint32_t)(in->l2 >> 2) << 2));
    packets[2] = grip_xt_packet(2, ((uint32_t)GRIP_XT_THROTTLE << 8) | (hat2 << 4) | hat1);
    packets[3] = grip_xt_packet(3, (buttons << 3) | GRIP_XT_ID);
}

#endif // GRIP_XT_H
