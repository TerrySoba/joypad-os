// wii_classic_host.c - Wii Classic Controllers, one player per I2C port

#include "wii_classic_host.h"
#include "lib/wii_ext/wii_ext.h"
#include "core/router/router.h"
#include "core/input_event.h"
#include "core/buttons.h"
#include "core/services/players/manager.h"
#include "platform/platform.h"
#include "platform/platform_i2c.h"
#include "hardware/gpio.h"
#include <stdio.h>
#include <string.h>

#define DEV_ADDR_BASE       0xC0

#define PROBE_INTERVAL_US   250000   // empty port
#define RETRY_INTERVAL_US   2000000  // something answered, but it can't be used
#define POLL_INTERVAL_US    5000     // 200 reports per second
#define READ_DELAY_US       300      // from setting the register to reading it
#define MAX_FAILURES        5        // failed reads in a row = unplugged

#define REG_REPORT          0x00
#define REG_FORMAT          0xFE
#define REPORT_LEN          6        // data format 1

// Sticks, in the parser's 0..1023 units. One step is 16 on the left stick
// (6 bits) and 32 on the right stick (5 bits).
#define STICK_CENTER        512
#define STICK_CENTER_MAX    128      // a first reading further off isn't at rest
#define STICK_TRAVEL        352      // each way; grows as the stick moves further

// Analog triggers, in their native 0..31 steps
#define TRIGGER_REST_MAX    8        // a first reading above this isn't at rest
#define TRIGGER_FULL        28
#define TRIGGER_PRESSED     128      // 0..255 level that also counts as a button

// A controller becomes a player once a button, trigger or stick is used, like
// Bluetooth controllers. One left plugged in doesn't take player 1.
#define STICK_ACTIVE        50

typedef struct {
    platform_i2c_t      bus;
    wii_ext_transport_t io;
    wii_ext_t           ext;

    bool     connected;         // a Classic Controller answered
    bool     reading;           // register set, report not read yet
    bool     calibrated;        // center and rest are known
    bool     player;            // sending events
    uint8_t  failures;
    uint32_t wait_start_us;
    uint32_t wait_us;

    uint16_t center[4];         // LX, LY, RX, RY
    uint16_t travel[4][2];      // furthest below and above the center
    uint8_t  rest[2];           // LT, RT
} classic_port_t;

static classic_port_t ports[WII_CLASSIC_MAX_PORTS];
static uint8_t port_count = 0;

// ============================================================================
// I2C
// ============================================================================

static int io_write(void* ctx, uint8_t addr, const uint8_t* data, uint16_t len)
{
    return platform_i2c_write((platform_i2c_t)ctx, addr, data, len);
}

static int io_read(void* ctx, uint8_t addr, uint8_t* data, uint16_t len)
{
    return platform_i2c_read((platform_i2c_t)ctx, addr, data, len);
}

static void io_delay(uint32_t us)
{
    platform_sleep_us(us);
}

static bool write_bytes(classic_port_t* p, const uint8_t* data, size_t len)
{
    return platform_i2c_write(p->bus, WII_EXT_I2C_ADDR, data, len) == 0;
}

// If the Pico restarts during a read, the controller keeps its power and can
// hold SDA low, waiting for the rest of the clocks. Clock it free, then send a
// stop. Lines are only ever pulled low or released.
static void free_bus(uint8_t sda, uint8_t scl)
{
    const uint8_t pins[2] = { sda, scl };
    for (int i = 0; i < 2; i++) {
        gpio_init(pins[i]);             // input, output level low
        gpio_pull_up(pins[i]);
    }
    platform_sleep_us(50);
    if (gpio_get(sda)) return;

    for (int i = 0; i < 9 && !gpio_get(sda); i++) {
        gpio_set_dir(scl, GPIO_OUT);
        platform_sleep_us(20);
        gpio_set_dir(scl, GPIO_IN);
        platform_sleep_us(20);
    }
    gpio_set_dir(scl, GPIO_OUT);
    platform_sleep_us(20);
    gpio_set_dir(sda, GPIO_OUT);
    platform_sleep_us(20);
    gpio_set_dir(scl, GPIO_IN);
    platform_sleep_us(20);
    gpio_set_dir(sda, GPIO_IN);
    platform_sleep_us(20);
}

// ============================================================================
// MAPPING
// ============================================================================

static void calibrate(classic_port_t* p, const wii_ext_state_t* s)
{
    for (int i = 0; i < 4; i++) {
        int offset = (int)s->analog[i] - STICK_CENTER;
        bool at_rest = offset >= -STICK_CENTER_MAX && offset <= STICK_CENTER_MAX;
        p->center[i] = at_rest ? s->analog[i] : STICK_CENTER;
        p->travel[i][0] = p->travel[i][1] = STICK_TRAVEL;
    }
    for (int i = 0; i < 2; i++) {
        uint16_t raw = s->analog[WII_AXIS_LT + i] >> 5;
        p->rest[i] = raw < TRIGGER_REST_MAX ? (uint8_t)raw : TRIGGER_REST_MAX;
    }
    p->calibrated = true;
}

// -> 0..255 with the center at 128. Each side is scaled on its own, so uneven
// travel doesn't move the center. The first step either way counts as center,
// because a resting stick can flicker between two steps.
static uint8_t map_stick(classic_port_t* p, int axis, uint16_t raw, bool invert)
{
    int d = (int)raw - p->center[axis];
    const int side = d > 0;
    int mag = d < 0 ? -d : d;

    if (mag > p->travel[axis][side]) p->travel[axis][side] = (uint16_t)mag;

    const int step = axis < WII_AXIS_RX ? 16 : 32;
    mag = mag > step ? mag - step : 0;
    const int span = p->travel[axis][side] - step;

    const bool high = invert ? d < 0 : d > 0;
    return (uint8_t)(high ? 128 + mag * 127 / span : 128 - mag * 128 / span);
}

// -> 0..255. Triggers don't rest at exactly 0, and some stop short of 31.
static uint8_t map_trigger(classic_port_t* p, int side, uint16_t value, bool click)
{
    const uint8_t raw = (uint8_t)(value >> 5);
    if (raw < p->rest[side]) p->rest[side] = raw;
    if (click) return 255;

    const int travel = raw - p->rest[side] - 1;     // one step of play
    const int span = TRIGGER_FULL - p->rest[side] - 1;
    if (travel <= 0) return 0;
    return travel >= span ? 255 : (uint8_t)(travel * 255 / span);
}

static void map_controller(classic_port_t* p, const wii_ext_state_t* s, input_event_t* ev)
{
    // Face buttons by position: b = bottom, a = right, y = left, x = top
    static const struct { uint32_t wii, jp; } map[] = {
        { WII_BTN_B,     JP_BUTTON_B1 },
        { WII_BTN_A,     JP_BUTTON_B2 },
        { WII_BTN_Y,     JP_BUTTON_B3 },
        { WII_BTN_X,     JP_BUTTON_B4 },
        { WII_BTN_MINUS, JP_BUTTON_S1 },
        { WII_BTN_PLUS,  JP_BUTTON_S2 },
        { WII_BTN_HOME,  JP_BUTTON_A1 },
        { WII_BTN_DU,    JP_BUTTON_DU },
        { WII_BTN_DD,    JP_BUTTON_DD },
        { WII_BTN_DL,    JP_BUTTON_DL },
        { WII_BTN_DR,    JP_BUTTON_DR },
    };
    for (unsigned i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (s->buttons & map[i].wii) ev->buttons |= map[i].jp;
    }

    const bool l = s->buttons & WII_BTN_L, r = s->buttons & WII_BTN_R;
    const bool zl = s->buttons & WII_BTN_ZL, zr = s->buttons & WII_BTN_ZR;
    bool l1, r1;

    if (wii_ext_type(&p->ext) == WII_EXT_TYPE_CLASSIC_PRO) {
        // L/R are shoulder buttons and ZL/ZR the triggers below. All digital.
        l1 = l;
        r1 = r;
        ev->analog[ANALOG_L2] = zl ? 255 : 0;
        ev->analog[ANALOG_R2] = zr ? 255 : 0;
        ev->layout = LAYOUT_WII_CLASSIC_PRO;
    } else {
        // L/R are analog triggers that click at the end, so they have to be
        // L2/R2. Using the click as L1/R1 would press two buttons at once.
        l1 = zl;
        r1 = zr;
        ev->analog[ANALOG_L2] = map_trigger(p, 0, s->analog[WII_AXIS_LT], l);
        ev->analog[ANALOG_R2] = map_trigger(p, 1, s->analog[WII_AXIS_RT], r);
        ev->layout = LAYOUT_WII_CLASSIC;
    }
    if (l1) ev->buttons |= JP_BUTTON_L1;
    if (r1) ev->buttons |= JP_BUTTON_R1;
    if (ev->analog[ANALOG_L2] >= TRIGGER_PRESSED) ev->buttons |= JP_BUTTON_L2;
    if (ev->analog[ANALOG_R2] >= TRIGGER_PRESSED) ev->buttons |= JP_BUTTON_R2;

    // Up is high on the Wii and low here.
    ev->analog[ANALOG_LX] = map_stick(p, WII_AXIS_LX, s->analog[WII_AXIS_LX], false);
    ev->analog[ANALOG_LY] = map_stick(p, WII_AXIS_LY, s->analog[WII_AXIS_LY], true);
    ev->analog[ANALOG_RX] = map_stick(p, WII_AXIS_RX, s->analog[WII_AXIS_RX], false);
    ev->analog[ANALOG_RY] = map_stick(p, WII_AXIS_RY, s->analog[WII_AXIS_RY], true);
    ev->button_count = 4;
}

static bool in_use(const input_event_t* ev)
{
    if (ev->buttons) return true;       // includes pressed triggers
    const uint8_t sticks[4] = {
        ev->analog[ANALOG_LX], ev->analog[ANALOG_LY],
        ev->analog[ANALOG_RX], ev->analog[ANALOG_RY],
    };
    for (int i = 0; i < 4; i++) {
        if (sticks[i] < 128 - STICK_ACTIVE || sticks[i] > 128 + STICK_ACTIVE) return true;
    }
    return false;
}

// ============================================================================
// PORTS
// ============================================================================

static void wait_for(classic_port_t* p, uint32_t us)
{
    p->wait_start_us = platform_time_us();
    p->wait_us = us;
}

// Looks for a controller. wii_ext_start() retries for up to 200 ms if nothing
// answers, so it only runs after a single quick write was acknowledged.
static void connect_port(classic_port_t* p, uint8_t index)
{
    static const uint8_t init[2] = { 0xF0, 0x55 };      // also the first init step
    if (!write_bytes(p, init, sizeof(init))) {
        wait_for(p, PROBE_INTERVAL_US);
        return;
    }
    platform_sleep_us(READ_DELAY_US);

    if (!wii_ext_start(&p->ext)) {
        wait_for(p, RETRY_INTERVAL_US);
        return;
    }
    const wii_ext_type_t type = wii_ext_type(&p->ext);
    if (type != WII_EXT_TYPE_CLASSIC && type != WII_EXT_TYPE_CLASSIC_PRO) {
        printf("[wii_classic] Port %u: not a Classic Controller (type %d)\n", index + 1, type);
        wait_for(p, RETRY_INTERVAL_US);
        return;
    }

    // Format 1 is the default, but a controller that kept its power may still
    // be set to another one. The fifth ID byte is the current format.
    if (p->ext.id[4] != 1) {
        static const uint8_t format[2] = { REG_FORMAT, 1 };
        platform_sleep_us(READ_DELAY_US);
        if (!write_bytes(p, format, sizeof(format))) {
            wait_for(p, RETRY_INTERVAL_US);
            return;
        }
    }

    p->connected = true;
    p->reading = false;
    p->calibrated = false;
    p->player = false;
    p->failures = 0;
    printf("[wii_classic] Port %u: %s connected\n", index + 1,
           type == WII_EXT_TYPE_CLASSIC_PRO ? "Classic Controller Pro" : "Classic Controller");
    wait_for(p, POLL_INTERVAL_US);
}

static void disconnect_port(classic_port_t* p, uint8_t index)
{
    printf("[wii_classic] Port %u: disconnected\n", index + 1);
    if (p->player) {
        // Clear the router state first, while it can still find the player.
        router_device_disconnected(DEV_ADDR_BASE + index, 0);
        remove_players_by_address(DEV_ADDR_BASE + index, 0);
    }
    wii_ext_mark_disconnected(&p->ext);
    p->connected = false;
    p->player = false;
    wait_for(p, PROBE_INTERVAL_US);
}

// All bytes 0xFF (nothing driving the bus) or 0x00 (every button pressed)
static bool report_is_blank(const uint8_t* report)
{
    if (report[0] != 0x00 && report[0] != 0xFF) return false;
    for (int i = 1; i < REPORT_LEN; i++) {
        if (report[i] != report[0]) return false;
    }
    return true;
}

// One short transfer per call: set the register, then read it on a later pass.
static void poll_port(classic_port_t* p, uint8_t index)
{
    bool ok;
    if (!p->reading) {
        static const uint8_t reg = REG_REPORT;
        ok = write_bytes(p, &reg, 1);
        if (ok) {
            p->reading = true;
            wait_for(p, READ_DELAY_US);
            return;
        }
    } else {
        uint8_t report[REPORT_LEN];
        p->reading = false;
        ok = platform_i2c_read(p->bus, WII_EXT_I2C_ADDR, report, sizeof(report)) == 0 &&
             !report_is_blank(report);
        if (ok) {
            wii_ext_state_t state;
            memset(&state, 0, sizeof(state));
            wii_ext_parse_classic(&p->ext, report, &state);
            if (!p->calibrated) calibrate(p, &state);

            input_event_t ev;
            init_input_event(&ev);
            ev.dev_addr = DEV_ADDR_BASE + index;
            ev.instance = 0;
            ev.type = INPUT_TYPE_GAMEPAD;
            ev.transport = INPUT_TRANSPORT_NATIVE;
            map_controller(p, &state, &ev);

            p->failures = 0;
            if (!p->player) p->player = in_use(&ev);
            if (p->player) router_submit_input(&ev);
        }
    }

    // A single bad transfer is usually noise on the cable.
    if (!ok && ++p->failures >= MAX_FAILURES) {
        disconnect_port(p, index);
        return;
    }
    wait_for(p, POLL_INTERVAL_US);
}

// ============================================================================
// API
// ============================================================================

void wii_classic_host_init(const wii_classic_port_config_t* configs, uint8_t count)
{
    memset(ports, 0, sizeof(ports));
    port_count = count < WII_CLASSIC_MAX_PORTS ? count : WII_CLASSIC_MAX_PORTS;

    for (uint8_t i = 0; i < port_count; i++) {
        classic_port_t* p = &ports[i];
        const platform_i2c_config_t cfg = {
            .bus = configs[i].bus,
            .sda_pin = configs[i].sda_pin,
            .scl_pin = configs[i].scl_pin,
            .freq_hz = WII_CLASSIC_I2C_HZ,
        };
        free_bus(cfg.sda_pin, cfg.scl_pin);
        p->bus = platform_i2c_init(&cfg);
        if (!p->bus) {
            printf("[wii_classic] Port %u: I2C setup failed\n", i + 1);
            continue;
        }
        p->io.write = io_write;
        p->io.read = io_read;
        p->io.delay_us = io_delay;
        p->io.ctx = p->bus;
        wii_ext_attach(&p->ext, &p->io);
        wait_for(p, 0);
    }
}

static void wii_classic_host_task(void)
{
    for (uint8_t i = 0; i < port_count; i++) {
        classic_port_t* p = &ports[i];
        if (!p->bus || platform_time_us() - p->wait_start_us < p->wait_us) continue;
        if (p->connected) poll_port(p, i);
        else connect_port(p, i);
    }
}

uint8_t wii_classic_host_get_count(void)
{
    uint8_t count = 0;
    for (uint8_t i = 0; i < port_count; i++) {
        if (ports[i].connected) count++;
    }
    return count;
}

static bool wii_classic_is_connected(void)
{
    return wii_classic_host_get_count() > 0;
}

const InputInterface wii_classic_input_interface = {
    .name             = "Wii Classic",
    .source           = INPUT_SOURCE_NATIVE_WII,
    .init             = NULL,       // the app passes its pins to wii_classic_host_init()
    .task             = wii_classic_host_task,
    .is_connected     = wii_classic_is_connected,
    .get_device_count = wii_classic_host_get_count,
};
