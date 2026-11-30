// grip_tx.c - Gravis GrIP transmitter on the game port button lines (PIO)

#include "grip_tx.h"
#include "grip_tx.pio.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"

typedef struct {
    grip_tx_pins_t pins;
    uint sm;
    bool running;
    grip_tx_format_t format;

    uint32_t frame;     // GamePad Pro: last frame queued to the state machine

    // Xterminator: dma_data copies xt_words to the FIFO, then chains to
    // dma_ctrl, which restarts it by rewriting its read address from xt_start.
    uint dma_data;
    uint dma_ctrl;
    volatile uint32_t xt_words[GRIP_XT_PACKETS];
    const volatile uint32_t* xt_start;
} grip_tx_pad_t;

static PIO s_pio;
static uint s_gpp_offset;
static uint s_xt_offset;
static bool s_gpp_ready;
static bool s_xt_ready;
static grip_tx_pad_t s_pads[GRIP_TX_PADS];

static bool claim_xt_resources(void)
{
    if (!pio_can_add_program(s_pio, &grip_xt_tx_program)) return false;

    int ch[GRIP_TX_PADS * 2];
    for (int i = 0; i < GRIP_TX_PADS * 2; i++) {
        ch[i] = dma_claim_unused_channel(false);
        if (ch[i] < 0) {
            while (i-- > 0) dma_channel_unclaim((uint)ch[i]);
            return false;
        }
    }
    for (int p = 0; p < GRIP_TX_PADS; p++) {
        s_pads[p].dma_data = (uint)ch[p * 2];
        s_pads[p].dma_ctrl = (uint)ch[p * 2 + 1];
        s_pads[p].xt_start = s_pads[p].xt_words;
    }
    s_xt_offset = (uint)pio_add_program(s_pio, &grip_xt_tx_program);
    return true;
}

void grip_tx_init(const grip_tx_pins_t pins[GRIP_TX_PADS])
{
    if (s_gpp_ready) return;

    // Let the SDK choose the PIO: the CYW43 driver and WS2812 code claim
    // theirs dynamically too.
    uint sm0;
    if (!pio_claim_free_sm_and_add_program(&grip_tx_program, &s_pio, &sm0, &s_gpp_offset)) {
        return;
    }
    int sm1 = pio_claim_unused_sm(s_pio, false);
    if (sm1 < 0) {
        pio_remove_program_and_unclaim_sm(&grip_tx_program, s_pio, sm0, s_gpp_offset);
        return;
    }

    s_pads[0] = (grip_tx_pad_t){ .pins = pins[0], .sm = sm0 };
    s_pads[1] = (grip_tx_pad_t){ .pins = pins[1], .sm = (uint)sm1 };
    s_gpp_ready = true;
    s_xt_ready = claim_xt_resources();
}

bool grip_tx_available(grip_tx_format_t format)
{
    return format == GRIP_TX_XT ? s_xt_ready : s_gpp_ready;
}

// ============================================================================
// START / STOP
// ============================================================================

// Set up the state machine, stopped, with both lines released.
static void sm_prepare(grip_tx_pad_t* p, uint offset, pio_sm_config* c, float clkdiv)
{
    const uint clk = p->pins.pin_clock;
    const uint data = p->pins.pin_data;
    const uint32_t mask = (1u << clk) | (1u << data);

    sm_config_set_sideset_pins(c, clk);
    sm_config_set_out_pins(c, data, 1);
    sm_config_set_set_pins(c, data, 1);
    sm_config_set_clkdiv(c, clkdiv);

    // Lines released before the pins move from SIO to the PIO.
    pio_sm_set_pins_with_mask(s_pio, p->sm, 0, mask);
    pio_sm_set_pindirs_with_mask(s_pio, p->sm, mask, mask);
    pio_sm_init(s_pio, p->sm, offset, c);       // also empties the FIFO
}

static void sm_start(grip_tx_pad_t* p, grip_tx_format_t format)
{
    pio_gpio_init(s_pio, p->pins.pin_clock);
    pio_gpio_init(s_pio, p->pins.pin_data);
    pio_sm_set_enabled(s_pio, p->sm, true);
    p->format = format;
    p->running = true;
}

static void gpp_start(grip_tx_pad_t* p, uint32_t frame)
{
    pio_sm_config c = grip_tx_program_get_default_config(s_gpp_offset);
    sm_config_set_out_shift(&c, true, false, 32);
    sm_prepare(p, s_gpp_offset, &c,
               (float)clock_get_hz(clk_sys) /
               ((float)GRIP_TX_CLOCK_HZ * grip_tx_CYCLES_PER_BIT));

    pio_sm_put(s_pio, p->sm, ~frame);           // inverted by the MOSFETs
    p->frame = frame;
    sm_start(p, GRIP_TX_GPP);
}

static void xt_start(grip_tx_pad_t* p)
{
    pio_sm_config c = grip_xt_tx_program_get_default_config(s_xt_offset);
    sm_config_set_out_shift(&c, false, false, 32);
    sm_prepare(p, s_xt_offset, &c,
               (float)clock_get_hz(clk_sys) * GRIP_TX_XT_STEP_US /
               (1000000.0f * grip_xt_tx_CYCLES_PER_STEP));

    dma_channel_config d = dma_channel_get_default_config(p->dma_data);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
    channel_config_set_read_increment(&d, true);
    channel_config_set_write_increment(&d, false);
    channel_config_set_dreq(&d, pio_get_dreq(s_pio, p->sm, true));
    channel_config_set_chain_to(&d, p->dma_ctrl);
    dma_channel_configure(p->dma_data, &d, &s_pio->txf[p->sm], p->xt_words,
                          GRIP_XT_PACKETS, false);

    dma_channel_config r = dma_channel_get_default_config(p->dma_ctrl);
    channel_config_set_transfer_data_size(&r, DMA_SIZE_32);
    channel_config_set_read_increment(&r, false);
    channel_config_set_write_increment(&r, false);
    dma_channel_configure(p->dma_ctrl, &r, &dma_hw->ch[p->dma_data].al3_read_addr_trig,
                          &p->xt_start, 1, true);

    sm_start(p, GRIP_TX_XT);
}

static void xt_stop_dma(grip_tx_pad_t* p)
{
    // RP2350-E5: an aborted channel can still trigger the one it chains to, so
    // disable both before aborting either.
    const uint32_t mask = (1u << p->dma_data) | (1u << p->dma_ctrl);
    hw_clear_bits(&dma_hw->ch[p->dma_data].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    hw_clear_bits(&dma_hw->ch[p->dma_ctrl].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    dma_hw->abort = mask;
    while ((dma_hw->abort & mask) ||
           dma_channel_is_busy(p->dma_data) || dma_channel_is_busy(p->dma_ctrl)) {
        tight_loop_contents();
    }
}

void grip_tx_stop(uint8_t pad)
{
    if (pad >= GRIP_TX_PADS) return;
    grip_tx_pad_t* p = &s_pads[pad];
    if (!p->running) return;

    if (p->format == GRIP_TX_XT) xt_stop_dma(p);
    pio_sm_set_enabled(s_pio, p->sm, false);

    const uint pins[] = { p->pins.pin_clock, p->pins.pin_data };
    for (int i = 0; i < 2; i++) {
        gpio_put(pins[i], 0);
        gpio_set_dir(pins[i], GPIO_OUT);
        gpio_set_function(pins[i], GPIO_FUNC_SIO);
    }
    p->running = false;
}

// ============================================================================
// SEND
// ============================================================================

void grip_tx_send(uint8_t pad, uint32_t frame)
{
    if (!s_gpp_ready || pad >= GRIP_TX_PADS) return;
    grip_tx_pad_t* p = &s_pads[pad];

    if (p->running && p->format != GRIP_TX_GPP) grip_tx_stop(pad);
    if (!p->running) {
        gpp_start(p, frame);
    } else if (frame != p->frame && pio_sm_is_tx_fifo_empty(s_pio, p->sm)) {
        // Never queue more than one frame, so input lag stays below two frames.
        pio_sm_put(s_pio, p->sm, ~frame);
        p->frame = frame;
    }
}

void grip_tx_send_xt(uint8_t pad, const uint32_t packets[GRIP_XT_PACKETS])
{
    if (!s_xt_ready || pad >= GRIP_TX_PADS) return;
    grip_tx_pad_t* p = &s_pads[pad];

    // Word writes are atomic, so the DMA never sees a partly updated packet.
    for (int i = 0; i < GRIP_XT_PACKETS; i++) {
        p->xt_words[i] = ~packets[i] << (32 - GRIP_XT_PACKET_BITS);
    }

    if (p->running && p->format != GRIP_TX_XT) grip_tx_stop(pad);
    if (!p->running) xt_start(p);
}
