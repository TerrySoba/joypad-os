// Host-side test for the runtime profile gestures (live remap and rapid-fire).
// Runs the real runtime_profile.c with stubbed time, LEDs and base profile.
//
// Build and run from the repo root:
//   cc -std=gnu11 -Wall -Wextra -Itests/runtime_profile/stubs -Isrc -o /tmp/test_runtime_profile tests/runtime_profile/test_runtime_profile.c src/core/services/profiles/runtime_profile.c && /tmp/test_runtime_profile

#include <stdio.h>
#include <stdlib.h>
#include "core/buttons.h"
#include "core/router/router.h"
#include "core/services/profiles/runtime_profile.h"

#define CHECK(cond) do { if (!(cond)) { \
    printf("FAIL line %d: %s\n", __LINE__, #cond); exit(1); } } while (0)

#define PAD1 0x10000u
#define PAD2 0x10100u
#define REMAP_COMBO (JP_BUTTON_S1 | JP_BUTTON_B4)
#define RAPID_COMBO (JP_BUTTON_S1 | JP_BUTTON_B3)

// --- stubs ------------------------------------------------------------------
static uint32_t now_ms, blink_until;
static const profile_t* base_profile;
static profile_t runtime_prof;

uint32_t platform_time_ms(void) { return now_ms; }
void leds_indicate_profile(uint8_t index) { (void)index; }
bool leds_is_indicating(void) { return false; }
void profile_indicator_trigger(uint8_t index, uint8_t players)
{
    (void)players;
    blink_until = now_ms + 300u * (index + 1u);
}
bool profile_indicator_is_active(void) { return now_ms < blink_until; }
output_target_t router_get_primary_output(void) { return OUTPUT_TARGET_GAMEPORT; }

// Like profile.c: a built runtime profile hides the normal one.
const profile_t* profile_get_active(output_target_t output)
{
    const profile_t* rt = runtime_profile_get_active(output);
    return rt ? rt : base_profile;
}

// --- config (same buttons as router.c) --------------------------------------
static const uint32_t outputs[] = {
    JP_BUTTON_B1, JP_BUTTON_B2, JP_BUTTON_B3, JP_BUTTON_B4,
    JP_BUTTON_L1, JP_BUTTON_R1, JP_BUTTON_L2, JP_BUTTON_R2,
};
static profile_t runtime_prof = { .name = "runtime", .l2_threshold = 128, .r2_threshold = 128 };
static const runtime_profile_output_config_t output_config = {
    .output_buttons = outputs,
    .output_button_count = 8,
    .input_mask = JP_BUTTON_B1 | JP_BUTTON_B2 | JP_BUTTON_B3 | JP_BUTTON_B4 |
                  JP_BUTTON_L1 | JP_BUTTON_R1 | JP_BUTTON_L2 | JP_BUTTON_R2 |
                  JP_BUTTON_L3 | JP_BUTTON_R3 | JP_BUTTON_A1 |
                  JP_BUTTON_L4 | JP_BUTTON_R4 | JP_BUTTON_L5 | JP_BUTTON_R5,
    .hold_ms = 2000,
    .profile = &runtime_prof,
};
static runtime_profile_config_t config;

// Like the 4-axis game port mode
static const button_map_entry_t base_map[] = {
    MAP_BUTTON(JP_BUTTON_R2, JP_BUTTON_B1),
    MAP_BUTTON(JP_BUTTON_L2, JP_BUTTON_B2),
    MAP_BUTTON(JP_BUTTON_R1, JP_BUTTON_B3),
    MAP_BUTTON(JP_BUTTON_L1, JP_BUTTON_B4),
};
static const profile_t mapped_base = { .button_map = base_map, .button_map_count = 4 };
static const profile_t plain_base = { .button_map = NULL, .button_map_count = 0 };

// --- helpers ----------------------------------------------------------------
static void reset(const profile_t* base)
{
    now_ms = 1000;
    blink_until = 0;
    base_profile = base;
    config.output_configs[OUTPUT_TARGET_GAMEPORT] = &output_config;
    runtime_profile_init(&config);
}

static void send(uint32_t pad, uint32_t buttons, int ms)
{
    for (int t = 0; t < ms; t += 4) {
        now_ms += 4;
        runtime_profile_check_combo_from(pad, buttons, 0, 0);
    }
}

static void tap(uint32_t pad, uint32_t button)
{
    send(pad, button, 100);
    send(pad, 0, 1000);
}

static void enter(uint32_t pad, uint32_t combo)
{
    send(pad, combo, 2100);
    send(pad, 0, 1000);
}

// What a pressed button turns into (profile_apply's button mapping)
static uint32_t out(uint32_t button)
{
    const profile_t* p = profile_get_active(OUTPUT_TARGET_GAMEPORT);
    uint32_t result = 0, mapped = 0;
    for (uint8_t i = 0; i < p->button_map_count; i++) {
        if (button & p->button_map[i].input) result |= p->button_map[i].output;
        mapped |= p->button_map[i].input;
    }
    return result | (button & ~mapped);
}

// --- tests ------------------------------------------------------------------
static void test_full_remap(void)
{
    static const uint32_t in[8] = {
        JP_BUTTON_B2, JP_BUTTON_B1, JP_BUTTON_B3, JP_BUTTON_B4,
        JP_BUTTON_R1, JP_BUTTON_L1, JP_BUTTON_L2, JP_BUTTON_R2,
    };
    reset(&mapped_base);
    enter(PAD1, REMAP_COMBO);
    CHECK(runtime_profile_is_mapping());
    for (int i = 0; i < 8; i++) {
        CHECK(runtime_profile_is_mapping());
        tap(PAD1, in[i]);
    }
    CHECK(!runtime_profile_is_mapping());
    for (int i = 0; i < 8; i++) CHECK(out(in[i]) == outputs[i]);
    CHECK(out(JP_BUTTON_L3) == 0 && out(JP_BUTTON_R5) == 0);
    CHECK(out(JP_BUTTON_DU) == JP_BUTTON_DU);

    // Rapid-fire on one button leaves the disabled ones disabled.
    enter(PAD1, RAPID_COMBO);
    tap(PAD1, JP_BUTTON_L3);
    tap(PAD1, JP_BUTTON_S1);
    CHECK(!runtime_profile_is_active());
    CHECK(out(JP_BUTTON_L3) == 0 && out(JP_BUTTON_R3) == 0 && out(JP_BUTTON_R5) == 0);
}

static void test_select_saves_early(void)
{
    // A base profile without a map: everything else passes through.
    reset(&plain_base);
    enter(PAD1, REMAP_COMBO);
    tap(PAD1, JP_BUTTON_B2);
    tap(PAD1, JP_BUTTON_B1);
    tap(PAD1, JP_BUTTON_S1);
    CHECK(!runtime_profile_is_active());
    CHECK(out(JP_BUTTON_B2) == JP_BUTTON_B1 && out(JP_BUTTON_B1) == JP_BUTTON_B2);
    CHECK(out(JP_BUTTON_B3) == JP_BUTTON_B3 && out(JP_BUTTON_L3) == JP_BUTTON_L3);
    CHECK(out(JP_BUTTON_S1) == JP_BUTTON_S1);

    // With a map: unassigned buttons keep it, assigned ones don't.
    reset(&mapped_base);
    enter(PAD1, REMAP_COMBO);
    tap(PAD1, JP_BUTTON_L1);
    tap(PAD1, JP_BUTTON_S1);
    CHECK(!runtime_profile_is_active());
    CHECK(out(JP_BUTTON_L1) == JP_BUTTON_B1);
    CHECK(out(JP_BUTTON_R2) == JP_BUTTON_B1 && out(JP_BUTTON_L2) == JP_BUTTON_B2);
    CHECK(out(JP_BUTTON_R1) == JP_BUTTON_B3 && out(JP_BUTTON_B4) == JP_BUTTON_B4);

    // Rapid-fire adds to that instead of overwriting it.
    enter(PAD1, RAPID_COMBO);
    tap(PAD1, JP_BUTTON_L3);
    tap(PAD1, JP_BUTTON_S1);
    CHECK(out(JP_BUTTON_R2) == JP_BUTTON_B1 && out(JP_BUTTON_R1) == JP_BUTTON_B3);
    CHECK(out(JP_BUTTON_L3) == JP_BUTTON_L3);

    // The second remap starts from the normal profile, not the first remap.
    enter(PAD1, REMAP_COMBO);
    tap(PAD1, JP_BUTTON_B4);
    tap(PAD1, JP_BUTTON_S1);
    CHECK(out(JP_BUTTON_B4) == JP_BUTTON_B1 && out(JP_BUTTON_L1) == JP_BUTTON_B4);
}

static void test_leaving_without_saving(void)
{
    // Holding the entry combo longer doesn't count as a press.
    reset(&mapped_base);
    send(PAD1, REMAP_COMBO, 5000);
    CHECK(runtime_profile_is_mapping());
    send(PAD1, 0, 1000);
    CHECK(runtime_profile_is_mapping());

    // Select with nothing assigned
    tap(PAD1, JP_BUTTON_S1);
    CHECK(!runtime_profile_is_active());
    CHECK(profile_get_active(OUTPUT_TARGET_GAMEPORT) == &mapped_base);

    // Start
    enter(PAD1, REMAP_COMBO);
    tap(PAD1, JP_BUTTON_B2);
    tap(PAD1, JP_BUTTON_S2);
    CHECK(!runtime_profile_is_active());
    CHECK(profile_get_active(OUTPUT_TARGET_GAMEPORT) == &mapped_base);
}

static void send_both(uint32_t pad1, uint32_t pad2, int ms)
{
    for (int t = 0; t < ms; t += 4) {
        send(PAD1, pad1, 4);
        send(PAD2, pad2, 4);
    }
}

static void test_two_controllers(void)
{
    // The other controller's reports don't reset the hold...
    reset(&plain_base);
    send_both(REMAP_COMBO, 0, 1500);
    CHECK(runtime_profile_is_mapping());
    send_both(0, 0, 1000);

    // ...and can't assign, save or cancel.
    tap(PAD2, JP_BUTTON_B3);
    tap(PAD2, JP_BUTTON_S1);
    tap(PAD2, JP_BUTTON_S2);
    CHECK(runtime_profile_is_mapping());
    send_both(JP_BUTTON_B2, 0, 100);
    send_both(0, 0, 1000);
    send_both(JP_BUTTON_S1, 0, 100);
    send_both(0, 0, 1000);
    CHECK(!runtime_profile_is_active());
    CHECK(out(JP_BUTTON_B2) == JP_BUTTON_B1 && out(JP_BUTTON_B3) == JP_BUTTON_B3);

    // Either controller can start the next one. Rapid-fire works the same way.
    send_both(0, RAPID_COMBO, 1500);
    CHECK(runtime_profile_is_active() && !runtime_profile_is_mapping());
    send_both(0, 0, 1000);
    tap(PAD1, JP_BUTTON_S1);
    CHECK(runtime_profile_is_active());
    tap(PAD2, JP_BUTTON_S1);
    CHECK(!runtime_profile_is_active());

    // A quick press on one controller doesn't block the other.
    reset(&plain_base);
    send_both(REMAP_COMBO, 0, 200);
    send_both(0, 0, 100);
    send_both(0, REMAP_COMBO, 1500);
    CHECK(runtime_profile_is_mapping());
}

static void test_disconnect(void)
{
    // During a remap: cleared, so output isn't frozen forever.
    reset(&mapped_base);
    enter(PAD1, REMAP_COMBO);
    tap(PAD1, JP_BUTTON_B2);
    runtime_profile_source_disconnected(PAD2);
    runtime_profile_source_disconnected(0);
    CHECK(runtime_profile_is_mapping());
    runtime_profile_source_disconnected(PAD1);
    CHECK(!runtime_profile_is_active());
    CHECK(profile_get_active(OUTPUT_TARGET_GAMEPORT) == &mapped_base);

    // During the hold: another controller can start, with a full hold.
    send(PAD1, REMAP_COMBO, 1900);
    runtime_profile_source_disconnected(PAD1);
    send(PAD2, REMAP_COMBO, 1900);
    CHECK(!runtime_profile_is_active());
    send(PAD2, REMAP_COMBO, 200);
    CHECK(runtime_profile_is_mapping());

    // During rapid-fire setup: closed, but rates stay.
    reset(&plain_base);
    enter(PAD1, RAPID_COMBO);
    tap(PAD1, JP_BUTTON_B1);
    runtime_profile_source_disconnected(PAD1);
    CHECK(!runtime_profile_is_active());
    const profile_t* p = profile_get_active(OUTPUT_TARGET_GAMEPORT);
    CHECK(p->button_map_count == 1 && p->button_map[0].autofire_period_ms == AUTOFIRE_30HZ);
}

static void test_polling(void)
{
    // A controller that only reports changes: polling runs out the hold.
    reset(&plain_base);
    runtime_profile_check_combo_from(PAD1, REMAP_COMBO, 0, 0);
    for (int t = 0; t < 2100; t += 4) {
        now_ms += 4;
        runtime_profile_check_combo(REMAP_COMBO, 0, 0);
    }
    CHECK(runtime_profile_is_mapping());

    // Output is frozen now, so the poll keeps repeating the entry combo. That
    // must not assign B4 or save.
    static const uint32_t reports[] = { 0, JP_BUTTON_B2, 0, JP_BUTTON_S1 };
    for (unsigned i = 0; i < sizeof(reports) / sizeof(reports[0]); i++) {
        runtime_profile_check_combo_from(PAD1, reports[i], 0, 0);
        for (int t = 0; t < 1000 && runtime_profile_is_mapping(); t += 4) {
            now_ms += 4;
            runtime_profile_check_combo(REMAP_COMBO, 0, 0);
        }
        CHECK(runtime_profile_is_mapping() == (i < 3));
    }
    CHECK(out(JP_BUTTON_B2) == JP_BUTTON_B1 && out(JP_BUTTON_B4) == JP_BUTTON_B4);
}

static void idle_task(int ms)
{
    for (int t = 0; t < ms; t += 4) {
        now_ms += 4;
        runtime_profile_task();
    }
}

static void test_task_repeats_owner(void)
{
    // 8BitDo M30 over Bluetooth: one report when the combo goes down, then
    // silence. runtime_profile_task() lets the hold run out.
    reset(&plain_base);
    runtime_profile_check_combo_from(PAD1, REMAP_COMBO, 0, 0);
    idle_task(1900);
    CHECK(!runtime_profile_is_mapping());
    idle_task(200);
    CHECK(runtime_profile_is_mapping());

    // The setup itself works from presses, with the task still running.
    runtime_profile_check_combo_from(PAD1, 0, 0, 0);
    idle_task(500);
    runtime_profile_check_combo_from(PAD1, JP_BUTTON_B2, 0, 0);
    idle_task(500);
    runtime_profile_check_combo_from(PAD1, 0, 0, 0);
    idle_task(500);
    CHECK(runtime_profile_is_mapping());
    runtime_profile_check_combo_from(PAD1, JP_BUTTON_S1, 0, 0);
    idle_task(500);
    CHECK(!runtime_profile_is_mapping());
    CHECK(out(JP_BUTTON_B2) == JP_BUTTON_B1);

    // A short press doesn't open anything, however long the pad stays quiet.
    reset(&plain_base);
    runtime_profile_check_combo_from(PAD1, REMAP_COMBO, 0, 0);
    idle_task(500);
    runtime_profile_check_combo_from(PAD1, 0, 0, 0);
    idle_task(5000);
    CHECK(!runtime_profile_is_active());

    // A second pad streaming reports doesn't disturb the quiet pad's hold,
    // and the task repeats the holder's buttons, not the other pad's.
    reset(&plain_base);
    runtime_profile_check_combo_from(PAD1, RAPID_COMBO, 0, 0);
    for (int t = 0; t < 2100; t += 4) {
        now_ms += 4;
        runtime_profile_check_combo_from(PAD2, JP_BUTTON_B1, 0, 0);
        runtime_profile_task();
    }
    CHECK(runtime_profile_is_active() && !runtime_profile_is_mapping());  // rapid-fire set
}

int main(void)
{
    test_full_remap();
    test_select_saves_early();
    test_leaving_without_saving();
    test_two_controllers();
    test_disconnect();
    test_polling();
    test_task_repeats_owner();
    printf("ALL PASS\n");
    return 0;
}
