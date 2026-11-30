// Host-side unit test for the Gravis Xterminator (GrIP) packet encoder.
//
// Decodes packets the way the Gravis Windows 9x driver (Xperience 4.4) does:
// same fields, CRC table, button numbers, hat values and pad identification.
// Also checks the rules Linux's grip driver uses to recognize the pad.
//
// Build (from repo root):
//   cc -std=c11 -Wall -Wextra -Isrc -Isrc/native/device/gameport -o /tmp/test_grip_xt tests/gameport_grip/test_grip_xt.c && /tmp/test_grip_xt
// Pass criterion: prints "ALL PASS".

#include <stdio.h>
#include <stdint.h>

#include "grip_xt.h"

static int failures;

#define CHECK(cond, ...) do { if (!(cond)) { \
    if (failures++ < 10) { printf("FAIL: " __VA_ARGS__); printf("\n"); } } } while (0)

typedef struct {
    int x, y;               // 0..255, 0 = left/up
    int flippers;           // 128 = center, higher = right flipper
    int throttle;
    unsigned hat1, hat2_lr, hat2_ud;
    unsigned buttons;       // bit n = Windows button n + 1
    int model;              // 0x0b = Xterminator Digital
} decoded_t;

// Remainder of an 8-bit value shifted left by 4, as in the driver's table.
static unsigned crc_table(unsigned byte)
{
    unsigned v = byte << 4;
    for (int bit = 11; bit >= 4; bit--) if (v & (1u << bit)) v ^= 0x17u << (bit - 4);
    return v & 0xF;
}

static int crc_ok(uint32_t packet)
{
    unsigned body = (packet & 0xFFFFF) >> 4;
    unsigned idx = (body & 0xFF) ^ (crc_table(body >> 8) << 4);
    return crc_table(idx) == (packet & 0xF);
}

static decoded_t decode(const uint32_t p[4])
{
    static const unsigned raw_mask[11] = {
        0x4, 0x8, 0x10, 0x20, 0x40, 0x80, 0x2, 0x1, 0x100, 0x400, 0x200
    };
    uint32_t w[4];
    for (int i = 0; i < 4; i++) w[i] = p[i] & 0x3FFF0;

    decoded_t d = {0};
    d.x = (int)((w[0] >> 6) & 0x3F) << 2;
    d.y = 0xFF - ((int)((w[0] >> 12) & 0x3F) << 2);
    d.flippers = 0x80 + (int)((w[1] >> 12) & 0x3F) * 2 - (int)((w[1] >> 6) & 0x3F) * 2;
    d.throttle = (int)((w[2] >> 12) & 0x3F);
    d.hat1 = (w[2] >> 4) & 0xF;
    d.hat2_lr = (w[2] >> 8) & 3;
    d.hat2_ud = (w[2] >> 10) & 3;

    unsigned raw = w[3] >> 7;
    for (int i = 0; i < 11; i++) if (raw & raw_mask[i]) d.buttons |= 1u << i;

    if (d.hat2_lr == 3 && d.hat2_ud == 3)      d.model = 0x0d;
    else if (d.hat2_ud == 3 && d.hat2_lr == 1) d.model = 0x14;
    else if (d.hat2_ud == 3)                   d.model = 0x0e;
    else                                       d.model = 0x0b;
    return d;
}

static decoded_t encode_decode(const grip_xt_input_t* in)
{
    uint32_t p[GRIP_XT_PACKETS];
    grip_xt_encode(in, p);
    for (unsigned i = 0; i < GRIP_XT_PACKETS; i++) {
        CHECK((p[i] >> 18) == i, "packet %u has number %u", i, (unsigned)(p[i] >> 18));
        CHECK(crc_ok(p[i]), "bad CRC in packet %u: 0x%05x", i, (unsigned)p[i]);
    }
    CHECK(((p[3] >> 4) & 7) != 0, "Linux would detect a BlackHawk");
    return decode(p);
}

static const grip_xt_input_t idle = { .lx = 128, .ly = 128, .rx = 128, .ry = 128 };

static void test_crc(void)
{
    // Each packet number and data value has exactly one valid CRC.
    for (uint32_t body = 0; body < 0x10000; body++) {
        uint32_t packet = grip_xt_packet(body >> 14, body & 0x3FFF);
        int valid = 0;
        for (uint32_t crc = 0; crc < 16; crc++) valid += crc_ok((body << 4) | crc);
        CHECK(packet >> 4 == body && crc_ok(packet) && valid == 1, "CRC of 0x%04x", (unsigned)body);
    }
}

static void test_axes(void)
{
    decoded_t d = encode_decode(&idle);
    CHECK(d.x == 128 && d.y == 127 && d.flippers == 128 && d.throttle == 32,
          "idle: x %d y %d flippers %d throttle %d", d.x, d.y, d.flippers, d.throttle);
    CHECK(!d.buttons && !d.hat1 && !d.hat2_lr && !d.hat2_ud && d.model == 0x0b, "idle not neutral");

    // Full travel stays inside the range real pads use: never 0 or 63.
    static const uint8_t ends[2] = { 0, 255 };
    for (int i = 0; i < 2; i++) {
        grip_xt_input_t in = idle;
        in.lx = in.ly = ends[i];
        uint32_t p[GRIP_XT_PACKETS];
        grip_xt_encode(&in, p);
        int x = (int)(p[0] >> 6) & 0x3F, y = (int)(p[0] >> 12) & 0x3F;
        int low = 32 - GRIP_XT_STICK_RANGE, high = 32 + GRIP_XT_STICK_RANGE;
        CHECK(x == (i ? high : low) && y == (i ? low : high) && low > 0 && high < 63,
              "stick %d sends x %d y %d", ends[i], x, y);
    }

    int last_x = -1, last_y = -1;
    for (int v = 0; v < 256; v++) {
        grip_xt_input_t in = idle;
        in.lx = in.ly = (uint8_t)v;
        d = encode_decode(&in);
        CHECK(d.x >= last_x && d.y >= last_y, "axis not monotonic at %d", v);
        // Before the driver stretches the range back out.
        int want = 128 + (v - 128) * GRIP_XT_STICK_RANGE / 32;
        CHECK(d.x - want <= 4 && want - d.x <= 4 && d.y - want <= 4 && want - d.y <= 4,
              "stick %d decoded as x %d y %d, expected about %d", v, d.x, d.y, want);
        last_x = d.x;
        last_y = d.y;

        in = idle;
        in.l2 = (uint8_t)v;
        CHECK(encode_decode(&in).flippers == 128 - v / 4 * 2, "L2 %d", v);
        in.r2 = (uint8_t)v;
        CHECK(encode_decode(&in).flippers == 128, "L2 + R2 %d must cancel out", v);
        in.l2 = 0;
        CHECK(encode_decode(&in).flippers == 128 + v / 4 * 2, "R2 %d", v);
    }
}

static void test_buttons(void)
{
    static const uint32_t order[11] = {
        JP_BUTTON_B1, JP_BUTTON_B2, JP_BUTTON_B3, JP_BUTTON_B4, JP_BUTTON_L1, JP_BUTTON_R1,
        JP_BUTTON_L3, JP_BUTTON_R3, JP_BUTTON_S1, JP_BUTTON_S2, JP_BUTTON_A2,
    };
    for (unsigned combo = 0; combo < 2048; combo++) {
        grip_xt_input_t in = idle;
        for (int i = 0; i < 11; i++) if (combo & (1u << i)) in.buttons |= order[i];
        decoded_t d = encode_decode(&in);
        CHECK(d.buttons == combo, "buttons 0x%03x decoded as 0x%03x", combo, d.buttons);
        CHECK(d.model == 0x0b, "buttons 0x%03x change the model", combo);
    }
    grip_xt_input_t in = idle;
    in.buttons = JP_BUTTON_A1;
    CHECK(encode_decode(&in).buttons == 1u << 10, "PS must be button 11");
    in.buttons = JP_BUTTON_L2 | JP_BUTTON_R2;
    CHECK(encode_decode(&in).buttons == 0, "L2/R2 are axes, not buttons");
}

static void test_hats(void)
{
    static const unsigned valid[9] = { 0x0, 0x8, 0xA, 0x2, 0x6, 0x4, 0x5, 0x1, 0x9 };
    static const uint8_t pos[3] = { 0, 128, 255 };

    for (unsigned dpad = 0; dpad < 16; dpad++) {
        for (int s = 0; s < 9; s++) {
            grip_xt_input_t in = idle;
            if (dpad & 1) in.buttons |= JP_BUTTON_DU;
            if (dpad & 2) in.buttons |= JP_BUTTON_DD;
            if (dpad & 4) in.buttons |= JP_BUTTON_DL;
            if (dpad & 8) in.buttons |= JP_BUTTON_DR;
            in.rx = pos[s % 3];
            in.ry = pos[s / 3];
            decoded_t d = encode_decode(&in);

            int ok = 0;
            for (int i = 0; i < 9; i++) ok |= d.hat1 == valid[i];
            CHECK(ok, "D-pad 0x%x gives invalid hat 0x%x", dpad, d.hat1);
            CHECK(d.hat2_lr != 3 && d.hat2_ud != 3 && d.model == 0x0b,
                  "right stick %d,%d changes the model to 0x%02x", in.rx, in.ry, (unsigned)d.model);
            CHECK(d.hat2_lr == (in.rx == 0 ? 1u : in.rx == 255 ? 2u : 0u) &&
                  d.hat2_ud == (in.ry == 255 ? 1u : in.ry == 0 ? 2u : 0u), "hat 2 direction");
        }
    }
    grip_xt_input_t in = idle;
    in.buttons = JP_BUTTON_DU | JP_BUTTON_DR;
    CHECK(encode_decode(&in).hat1 == 0xA, "up + right must be north-east");
}

int main(void)
{
    test_crc();
    test_axes();
    test_buttons();
    test_hats();
    if (failures) {
        printf("%d FAILURES\n", failures);
        return 1;
    }
    printf("ALL PASS\n");
    return 0;
}
