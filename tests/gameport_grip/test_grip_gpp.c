// Host-side unit test for the Gravis GamePad Pro (GrIP) packet encoder.
//
// For every button/direction combination the pad can send, checks that a host
// that starts listening at any of the 24 bit positions recovers the packet,
// and that only one alignment matches the tag and fixed zero bits.
//
// Build (from repo root):
//   cc -std=c11 -Wall -Wextra -Isrc -Isrc/native/device/gameport -o /tmp/test_grip_gpp tests/gameport_grip/test_grip_gpp.c && /tmp/test_grip_gpp
// Pass criterion: prints "ALL PASS".

#include <stdio.h>
#include <stdint.h>

#include "grip_gpp.h"

#define PACKET_MASK 0xFFFFFFu
#define FIXED_MASK  0xFE4210u   // tag + fixed zeros (bits 4, 9, 14, 17..23)

static int failures;

#define CHECK(cond, ...) do { if (!(cond)) { \
    if (failures++ < 10) { printf("FAIL: " __VA_ARGS__); printf("\n"); } } } while (0)

static uint32_t rotate(uint32_t v, unsigned n)
{
    return n ? ((v >> n) | (v << (GRIP_GPP_BITS - n))) & PACKET_MASK : v;
}

static void test_single_inputs(void)
{
    static const struct { const char* name; uint32_t buttons; uint8_t x, y; uint32_t bits; } t[] = {
        { "idle",     0,            128, 128, 0 },
        { "Create",   JP_BUTTON_S1, 128, 128, 1u << GRIP_GPP_BIT_SELECT },
        { "Options",  JP_BUTTON_S2, 128, 128, 1u << GRIP_GPP_BIT_START },
        { "R1",       JP_BUTTON_R1, 128, 128, 1u << 2 },
        { "Triangle", JP_BUTTON_B4, 128, 128, 1u << 3 },
        { "L1",       JP_BUTTON_L1, 128, 128, 1u << 5 },
        { "Circle",   JP_BUTTON_B2, 128, 128, 1u << 6 },
        { "Cross",    JP_BUTTON_B1, 128, 128, 1u << 7 },
        { "Square",   JP_BUTTON_B3, 128, 128, 1u << 8 },
        { "L2",       JP_BUTTON_L2, 128, 128, 1u << 10 },
        { "R2",       JP_BUTTON_R2, 128, 128, 1u << 11 },
        { "up",       0,            128, 0,   1u << 12 },
        { "down",     0,            128, 255, 1u << 13 },
        { "right",    0,            255, 128, 1u << 15 },
        { "left",     0,            0,   128, 1u << 16 },
        { "unmapped", JP_BUTTON_L3 | JP_BUTTON_R3 | JP_BUTTON_A1 | JP_BUTTON_A2, 128, 128, 0 },
        { "low edge",  0, GRIP_GPP_AXIS_LOW,  GRIP_GPP_AXIS_LOW,  0 },
        { "high edge", 0, GRIP_GPP_AXIS_HIGH, GRIP_GPP_AXIS_HIGH, 0 },
    };
    for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        uint32_t got = grip_gpp_encode(t[i].buttons, t[i].x, t[i].y);
        CHECK(got == (GRIP_GPP_TAG | t[i].bits), "%s: 0x%06x", t[i].name, (unsigned)got);
    }
}

static void test_all_alignments(void)
{
    static const uint32_t buttons[10] = {
        JP_BUTTON_S1, JP_BUTTON_S2, JP_BUTTON_R2, JP_BUTTON_B4, JP_BUTTON_L2,
        JP_BUTTON_B2, JP_BUTTON_B1, JP_BUTTON_B3, JP_BUTTON_L1, JP_BUTTON_R1,
    };
    static const uint8_t pos[3] = { 0, 128, 255 };

    for (unsigned combo = 0; combo < 1024; combo++) {
        uint32_t held = 0;
        for (int i = 0; i < 10; i++) if (combo & (1u << i)) held |= buttons[i];

        for (int d = 0; d < 9; d++) {
            uint32_t packet = grip_gpp_encode(held, pos[d % 3], pos[d / 3]);
            CHECK((packet & ~PACKET_MASK) == 0, "0x%08x is wider than 24 bits", (unsigned)packet);

            for (unsigned start = 0; start < GRIP_GPP_BITS; start++) {
                uint32_t heard = rotate(packet, start);
                unsigned matches = 0;
                uint32_t decoded = 0;
                for (unsigned n = 0; n < GRIP_GPP_BITS; n++) {
                    uint32_t v = rotate(heard, n);
                    if ((v & FIXED_MASK) == GRIP_GPP_TAG) { matches++; decoded = v; }
                }
                CHECK(matches == 1 && decoded == packet,
                      "packet 0x%06x from bit %u: %u matches, decoded 0x%06x",
                      (unsigned)packet, start, matches, (unsigned)decoded);
            }
        }
    }
}

int main(void)
{
    test_single_inputs();
    test_all_alignments();
    if (failures) {
        printf("%d FAILURES\n", failures);
        return 1;
    }
    printf("ALL PASS\n");
    return 0;
}
