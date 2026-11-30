// grip_tx.c - Gravis GrIP transmitter on the game port button lines (PIO)

#include "grip_tx.h"
#include "grip_tx.pio.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"

typedef struct {
    grip_tx_pins_t pins;
    uint sm;
    bool running;
    uint32_t frame;     // last frame queued to the state machine
} grip_tx_pad_t;

static PIO s_pio;
static uint s_offset;
static bool s_ready;
static grip_tx_pad_t s_pads[GRIP_TX_PADS];

bool grip_tx_init(const grip_tx_pins_t pins[GRIP_TX_PADS])
{
    if (s_ready) return true;

    // Let the SDK choose the PIO: the CYW43 driver and WS2812 code claim
    // theirs dynamically too.
    uint sm0;
    if (!pio_claim_free_sm_and_add_program(&grip_tx_program, &s_pio, &sm0, &s_offset)) {
        return false;
    }
    int sm1 = pio_claim_unused_sm(s_pio, false);
    if (sm1 < 0) {
        pio_remove_program_and_unclaim_sm(&grip_tx_program, s_pio, sm0, s_offset);
        return false;
    }

    s_pads[0] = (grip_tx_pad_t){ .pins = pins[0], .sm = sm0 };
    s_pads[1] = (grip_tx_pad_t){ .pins = pins[1], .sm = (uint)sm1 };
    s_ready = true;
    return true;
}

static void pad_start(grip_tx_pad_t* p, uint32_t frame)
{
    const uint clk = p->pins.pin_clock;
    const uint data = p->pins.pin_data;

    pio_sm_config c = grip_tx_program_get_default_config(s_offset);
    sm_config_set_sideset_pins(&c, clk);
    sm_config_set_out_pins(&c, data, 1);
    sm_config_set_out_shift(&c, true, false, 32);
    sm_config_set_clkdiv(&c, (float)clock_get_hz(clk_sys) /
                             ((float)GRIP_TX_CLOCK_HZ * grip_tx_CYCLES_PER_BIT));

    // Lines released before the pins move from SIO to the PIO.
    pio_sm_set_pins_with_mask(s_pio, p->sm, 0, (1u << clk) | (1u << data));
    pio_sm_set_pindirs_with_mask(s_pio, p->sm, (1u << clk) | (1u << data),
                                 (1u << clk) | (1u << data));
    pio_sm_init(s_pio, p->sm, s_offset, &c);    // also empties the FIFO

    pio_sm_put(s_pio, p->sm, ~frame);           // inverted by the MOSFETs
    p->frame = frame;

    pio_gpio_init(s_pio, clk);
    pio_gpio_init(s_pio, data);
    pio_sm_set_enabled(s_pio, p->sm, true);
    p->running = true;
}

void grip_tx_send(uint8_t pad, uint32_t frame)
{
    if (!s_ready || pad >= GRIP_TX_PADS) return;
    grip_tx_pad_t* p = &s_pads[pad];

    if (!p->running) {
        pad_start(p, frame);
    } else if (frame != p->frame && pio_sm_is_tx_fifo_empty(s_pio, p->sm)) {
        // Never queue more than one frame, so input lag stays below two frames.
        pio_sm_put(s_pio, p->sm, ~frame);
        p->frame = frame;
    }
}

void grip_tx_stop(uint8_t pad)
{
    if (!s_ready || pad >= GRIP_TX_PADS) return;
    grip_tx_pad_t* p = &s_pads[pad];
    if (!p->running) return;

    pio_sm_set_enabled(s_pio, p->sm, false);
    const uint pins[] = { p->pins.pin_clock, p->pins.pin_data };
    for (int i = 0; i < 2; i++) {
        gpio_put(pins[i], 0);
        gpio_set_dir(pins[i], GPIO_OUT);
        gpio_set_function(pins[i], GPIO_FUNC_SIO);
    }
    p->running = false;
}
