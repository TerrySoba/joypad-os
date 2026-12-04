// Host-side test for the Wii Classic Controller driver.
// Runs the real driver and protocol library against simulated controllers.
// I2C transfers and delays advance the clock, so it also measures how long the
// driver holds up the main loop.
//
// Build and run from the repo root:
//   cc -std=gnu11 -Wall -Itests/wii_classic/stubs -Isrc -o /tmp/test_wii_classic tests/wii_classic/test_wii_classic.c src/native/host/wii_ext/wii_classic_host.c src/lib/wii_ext/*.c && /tmp/test_wii_classic

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/buttons.h"
#include "core/input_event.h"
#include "core/router/router.h"
#include "hardware/gpio.h"
#include "native/host/wii_ext/wii_classic_host.h"
#include "platform/platform_i2c.h"

#define CHECK(cond) do { if (!(cond)) { \
    printf("FAIL line %d: %s\n", __LINE__, #cond); exit(1); } } while (0)

// --- simulated controllers ---------------------------------------------------
struct platform_i2c {
    bool plugged, ready;        // ready: F0=55 and FB=00 were written
    uint8_t id[6];
    uint8_t reg;
    int fail;                   // fail this many transfers
    int blank;                  // send this many reports of 0xFF
    uint8_t lx, ly, rx, ry, lt, rt;     // native steps
    uint16_t buttons;           // report bytes 4 and 5, 1 = pressed
    int writes;
};

static struct platform_i2c pads[2];
static uint32_t now_us;

uint32_t platform_time_us(void) { return now_us; }
uint32_t platform_time_ms(void) { return now_us / 1000; }
void platform_sleep_us(uint32_t us) { now_us += us; }

platform_i2c_t platform_i2c_init(const platform_i2c_config_t* cfg)
{
    CHECK(cfg->freq_hz == 100000);
    CHECK((cfg->bus == 0 && cfg->sda_pin == 12 && cfg->scl_pin == 13) ||
          (cfg->bus == 1 && cfg->sda_pin == 14 && cfg->scl_pin == 15));
    return &pads[cfg->bus];
}

static bool answers(struct platform_i2c* pad, uint8_t addr, size_t len)
{
    CHECK(addr == 0x52);
    now_us += 110;                      // start, address, stop
    if (!pad->plugged) return false;
    if (pad->fail > 0) { pad->fail--; return false; }
    now_us += 90 * (uint32_t)len;       // 9 bits per byte at 100 kHz
    return true;
}

int platform_i2c_write(platform_i2c_t pad, uint8_t addr, const uint8_t* data, size_t len)
{
    pad->writes++;
    if (!answers(pad, addr, len)) return -1;
    pad->reg = data[0];
    if (len == 2) {
        if (data[0] == 0xF0) CHECK(data[1] == 0x55);
        if (data[0] == 0xFB) { CHECK(data[1] == 0x00); pad->ready = true; }
        if (data[0] == 0xFE) pad->id[4] = data[1];
    }
    return 0;
}

int platform_i2c_read(platform_i2c_t pad, uint8_t addr, uint8_t* data, size_t len)
{
    if (!answers(pad, addr, len)) return -1;
    memset(data, 0, len);
    if (pad->reg == 0xFA) {
        memcpy(data, pad->id, len < 6 ? len : 6);
    } else if (pad->reg == 0x00) {
        CHECK(len == 6);
        if (!pad->ready || pad->blank > 0) {
            if (pad->blank > 0) pad->blank--;
            memset(data, 0xFF, len);
            return 0;
        }
        if (pad->id[4] != 1) {          // another format: meaningless as format 1
            memset(data, 0x5A, len);
            return 0;
        }
        // WiiBrew's table for data format 1
        data[0] = (uint8_t)(((pad->rx & 0x18) << 3) | pad->lx);
        data[1] = (uint8_t)(((pad->rx & 0x06) << 5) | pad->ly);
        data[2] = (uint8_t)(((pad->rx & 0x01) << 7) | ((pad->lt & 0x18) << 2) | pad->ry);
        data[3] = (uint8_t)(((pad->lt & 0x07) << 5) | pad->rt);
        data[4] = (uint8_t)(~(pad->buttons >> 8) | 0x01);
        data[5] = (uint8_t)~pad->buttons;
    }
    return 0;
}

// Report buttons: byte 4 in the high half, byte 5 in the low half
enum {
    DR = 0x8000, DD = 0x4000, L = 0x2000, MINUS = 0x1000, HOME = 0x0800,
    PLUS = 0x0400, R = 0x0200, ZL = 0x0080, B = 0x0040, Y = 0x0020,
    A = 0x0010, X = 0x0008, ZR = 0x0004, DL = 0x0002, DU = 0x0001,
};

// --- GPIO: a controller that holds SDA low for a few clocks ------------------
static int sda_held_clocks, stops;
static bool pin_out[32];

void gpio_init(unsigned pin) { pin_out[pin] = false; }
void gpio_pull_up(unsigned pin) { (void)pin; }
bool gpio_get(unsigned pin)
{
    if (pin == 12 && sda_held_clocks > 0) return false;
    return !pin_out[pin];
}
void gpio_set_dir(unsigned pin, bool out)
{
    if (pin == 13 && pin_out[13] && !out && sda_held_clocks > 0) sda_held_clocks--;
    if (pin == 12 && pin_out[12] && !out && !pin_out[13]) stops++;  // SDA rises, SCL high
    pin_out[pin] = out;
}

// --- router ------------------------------------------------------------------
static input_event_t last[2];
static int events[2], router_gone[2], player_gone[2];

void router_submit_input(const input_event_t* ev)
{
    CHECK(ev->dev_addr == 0xC0 || ev->dev_addr == 0xC1);
    CHECK(ev->instance == 0 && ev->transport == INPUT_TRANSPORT_NATIVE);
    last[ev->dev_addr - 0xC0] = *ev;
    events[ev->dev_addr - 0xC0]++;
}
void router_device_disconnected(uint8_t addr, int8_t instance)
{
    CHECK(instance == 0);
    CHECK(router_gone[addr - 0xC0] == player_gone[addr - 0xC0]);    // router first
    router_gone[addr - 0xC0]++;
}
void remove_players_by_address(int addr, int instance)
{
    CHECK(instance == 0);
    player_gone[addr - 0xC0]++;
}

// --- helpers -----------------------------------------------------------------
static uint32_t longest_us;

static void run(int ms)
{
    const uint32_t start = now_us;
    while (now_us - start < (uint32_t)ms * 1000u) {
        const uint32_t before = now_us;
        wii_classic_input_interface.task();
        if (now_us - before > longest_us) longest_us = now_us - before;
        now_us += 50;       // the rest of the main loop
    }
}

static void neutral(struct platform_i2c* pad)
{
    pad->lx = pad->ly = 32;
    pad->rx = pad->ry = 16;
    pad->lt = pad->rt = 0;
    pad->buttons = 0;
}

static void plug(int i, bool pro)
{
    struct platform_i2c* pad = &pads[i];
    memset(pad, 0, sizeof(*pad));
    const uint8_t id[6] = { pro, 0x00, 0xA4, 0x20, 0x01, 0x01 };
    memcpy(pad->id, id, sizeof(id));
    neutral(pad);
    pad->plugged = true;
}

static void start(void)
{
    static const wii_classic_port_config_t config[2] = { { 0, 12, 13 }, { 1, 14, 15 } };
    memset(pads, 0, sizeof(pads));
    memset(last, 0, sizeof(last));
    memset(events, 0, sizeof(events));
    memset(router_gone, 0, sizeof(router_gone));
    memset(player_gone, 0, sizeof(player_gone));
    longest_us = 0;
    wii_classic_host_init(config, 2);
}

static uint32_t press(int i, uint16_t buttons)
{
    pads[i].buttons = buttons;
    run(20);
    const uint32_t got = last[i].buttons;
    pads[i].buttons = 0;
    run(20);
    CHECK(last[i].buttons == 0);
    return got;
}

// --- tests -------------------------------------------------------------------
static void test_empty_ports(void)
{
    start();
    run(10000);
    CHECK(wii_classic_host_get_count() == 0 && events[0] == 0 && events[1] == 0);
    CHECK(longest_us <= 300);                       // both ports in one pass
    CHECK(pads[0].writes >= 38 && pads[0].writes <= 41);    // 4 per second
}

static void test_buttons(void)
{
    static const struct { uint16_t wii; uint32_t jp; } same[] = {
        { B, JP_BUTTON_B1 }, { A, JP_BUTTON_B2 }, { Y, JP_BUTTON_B3 }, { X, JP_BUTTON_B4 },
        { MINUS, JP_BUTTON_S1 }, { PLUS, JP_BUTTON_S2 }, { HOME, JP_BUTTON_A1 },
        { DU, JP_BUTTON_DU }, { DD, JP_BUTTON_DD }, { DL, JP_BUTTON_DL }, { DR, JP_BUTTON_DR },
        { MINUS | DD, JP_BUTTON_S1 | JP_BUTTON_DD },
    };
    for (int pro = 0; pro < 2; pro++) {
        start();
        plug(0, pro);
        run(500);
        CHECK(wii_classic_host_get_count() == 1);
        for (unsigned i = 0; i < sizeof(same) / sizeof(same[0]); i++) {
            CHECK(press(0, same[i].wii) == same[i].jp);
        }
        CHECK(press(0, L) == (pro ? JP_BUTTON_L1 : JP_BUTTON_L2));
        CHECK(press(0, R) == (pro ? JP_BUTTON_R1 : JP_BUTTON_R2));
        CHECK(press(0, ZL) == (pro ? JP_BUTTON_L2 : JP_BUTTON_L1));
        CHECK(press(0, ZR) == (pro ? JP_BUTTON_R2 : JP_BUTTON_R1));
        CHECK(last[0].layout == (pro ? LAYOUT_WII_CLASSIC_PRO : LAYOUT_WII_CLASSIC));
    }
}

static void test_triggers(void)
{
    // Original: analog, not resting at 0, clicks at the end, never reaches 31
    start();
    plug(0, false);
    pads[0].lt = 4;
    pads[0].rt = 2;
    run(500);
    CHECK(press(0, B) == JP_BUTTON_B1);
    CHECK(last[0].analog[ANALOG_L2] == 0 && last[0].analog[ANALOG_R2] == 0);
    uint8_t before = 0;
    for (pads[0].lt = 4; pads[0].lt <= 28; pads[0].lt++) {
        run(20);
        CHECK(last[0].analog[ANALOG_L2] >= before && last[0].analog[ANALOG_R2] == 0);
        CHECK(!(last[0].buttons & (JP_BUTTON_L1 | JP_BUTTON_R1 | JP_BUTTON_R2)));
        before = last[0].analog[ANALOG_L2];
    }
    CHECK(before == 255 && last[0].buttons == JP_BUTTON_L2);
    pads[0].lt = 25;
    pads[0].buttons = L;                // full press is one button
    run(20);
    CHECK(last[0].analog[ANALOG_L2] == 255 && last[0].buttons == JP_BUTTON_L2);

    // Held while plugging in: works once released
    start();
    plug(0, false);
    pads[0].rt = 31;
    run(500);
    CHECK(last[0].analog[ANALOG_R2] == 255);
    pads[0].rt = 3;
    run(20);
    CHECK(last[0].analog[ANALOG_R2] == 0 && last[0].buttons == 0);

    // Pro: sends 31 for L/R, which must not reach L2/R2
    start();
    plug(0, true);
    run(500);
    pads[0].lt = pads[0].rt = 31;
    pads[0].buttons = L | R;
    run(20);
    CHECK(last[0].buttons == (JP_BUTTON_L1 | JP_BUTTON_R1));
    CHECK(last[0].analog[ANALOG_L2] == 0 && last[0].analog[ANALOG_R2] == 0);
    neutral(&pads[0]);
    pads[0].buttons = ZL;
    run(20);
    CHECK(last[0].analog[ANALOG_L2] == 255 && last[0].analog[ANALOG_R2] == 0);
}

static void test_sticks(void)
{
    // Off-center sticks with uneven travel: 6..61 around 35, and 3..29 around 14
    start();
    plug(0, false);
    uint8_t* raw[4] = { &pads[0].lx, &pads[0].ly, &pads[0].rx, &pads[0].ry };
    static const int axis[4] = { ANALOG_LX, ANALOG_LY, ANALOG_RX, ANALOG_RY };
    static const uint8_t lo[4] = { 6, 6, 3, 3 }, mid[4] = { 35, 35, 14, 14 }, hi[4] = { 61, 61, 29, 29 };
    for (int i = 0; i < 4; i++) *raw[i] = mid[i];
    run(500);
    CHECK(events[0] == 0);              // resting sticks don't claim a player
    press(0, B);

    for (int i = 0; i < 4; i++) {
        const bool up_is_high = i & 1;
        *raw[i] = lo[i];
        run(20);
        CHECK(last[0].analog[axis[i]] == (up_is_high ? 255 : 0));
        *raw[i] = hi[i];
        run(20);
        CHECK(last[0].analog[axis[i]] == (up_is_high ? 0 : 255));

        // Steady and monotonic; flicker by one step at rest stays centered
        int before = up_is_high ? 256 : -1;
        for (int v = lo[i]; v <= hi[i]; v++) {
            *raw[i] = (uint8_t)v;
            run(20);
            const int got = last[0].analog[axis[i]];
            CHECK(up_is_high ? got <= before : got >= before);
            if (abs(v - mid[i]) <= 1) CHECK(got == 128);
            else CHECK(got != 128);
            for (int j = 0; j < 4; j++) if (j != i) CHECK(last[0].analog[axis[j]] == 128);
            before = got;
        }
        *raw[i] = mid[i];
        run(20);
        CHECK(last[0].analog[axis[i]] == 128);
    }

    // Pushed while plugging in: still centered after letting go
    start();
    plug(0, true);
    pads[0].lx = 60;
    run(500);
    CHECK(events[0] > 0 && last[0].analog[ANALOG_LX] == 255);   // moving it claims a player
    pads[0].lx = 32;
    run(20);
    CHECK(last[0].analog[ANALOG_LX] == 128);
}

static void test_two_players(void)
{
    start();
    plug(0, true);
    plug(1, false);
    run(500);
    CHECK(wii_classic_host_get_count() == 2);
    CHECK(events[0] == 0 && events[1] == 0);        // plugged in, but not used yet

    pads[1].buttons = A;
    run(20);
    CHECK(events[0] == 0 && last[1].buttons == JP_BUTTON_B2);
    pads[0].buttons = X;
    run(20);
    CHECK(last[0].buttons == JP_BUTTON_B4 && last[1].buttons == JP_BUTTON_B2);

    // Held buttons keep reporting, for the hold hotkeys
    const int before[2] = { events[0], events[1] };
    longest_us = 0;
    run(1000);
    for (int i = 0; i < 2; i++) {
        CHECK(events[i] - before[i] > 120 && events[i] - before[i] <= 200);
    }
    CHECK(longest_us <= 1400);          // at worst, one read from each port

    // Unplugging one doesn't affect the other
    pads[1].plugged = false;
    run(100);
    CHECK(router_gone[1] == 1 && player_gone[1] == 1);
    CHECK(router_gone[0] == 0 && player_gone[0] == 0);
    CHECK(wii_classic_host_get_count() == 1);
    const int other = events[0];
    run(1000);
    CHECK(events[0] - other > 120);

    // Swapped for another type, which has to be used again
    const int old = events[1];
    plug(1, true);
    run(500);
    CHECK(wii_classic_host_get_count() == 2 && events[1] == old);
    CHECK(press(1, L) == JP_BUTTON_L1);

    // Unplugged before being used: nothing to clean up
    pads[1].plugged = false;
    run(100);
    plug(1, true);
    run(500);
    pads[1].plugged = false;
    run(100);
    CHECK(router_gone[1] == 2 && player_gone[1] == 2);
}

static void test_bad_transfers(void)
{
    start();
    plug(0, true);
    pads[0].blank = 3;                  // must not become the center
    run(500);
    pads[0].buttons = B;
    run(20);
    CHECK(last[0].buttons == JP_BUTTON_B1 && last[0].analog[ANALOG_LX] == 128);

    // Short dropouts keep the last state
    for (int i = 0; i < 10; i++) {
        pads[0].fail = 4;
        run(50);
        pads[0].blank = 4;
        run(80);
    }
    CHECK(router_gone[0] == 0 && last[0].buttons == JP_BUTTON_B1);

    // A longer one is a disconnect, and the controller is set up again
    pads[0].ready = false;
    run(1000);
    CHECK(router_gone[0] == 1 && pads[0].ready && wii_classic_host_get_count() == 1);
    CHECK(last[0].buttons == JP_BUTTON_B1 && events[0] > 0);

    // Left in another data format by an earlier session
    start();
    plug(0, false);
    pads[0].id[4] = 3;
    run(500);
    CHECK(pads[0].id[4] == 1);
    CHECK(press(0, Y) == JP_BUTTON_B3);
}

static void test_other_accessory(void)
{
    start();
    plug(0, false);
    pads[0].id[5] = 0x00;               // Nunchuk
    pads[0].buttons = B;
    run(10000);
    CHECK(wii_classic_host_get_count() == 0 && events[0] == 0);
    CHECK(pads[0].writes < 60);         // only tried every 2 s

    // Replacing it with a Classic Controller works
    plug(0, true);
    run(2500);
    CHECK(wii_classic_host_get_count() == 1);
}

static void test_stuck_bus(void)
{
    for (int clocks = 0; clocks <= 9; clocks++) {
        sda_held_clocks = clocks;
        stops = 0;
        start();
        CHECK(sda_held_clocks == 0);
        CHECK(stops == (clocks > 0));
        CHECK(!pin_out[12] && !pin_out[13]);
    }
}

int main(void)
{
    now_us = 0xFFFFFFFFu - 2000000u;    // the clock wraps during the first test
    test_empty_ports();
    test_buttons();
    test_triggers();
    test_sticks();
    test_two_players();
    test_bad_transfers();
    test_other_accessory();
    test_stuck_bus();
    printf("ALL PASS\n");
    return 0;
}
