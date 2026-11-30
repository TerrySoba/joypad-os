// grip_tx.h - Gravis GrIP transmitter on the game port button lines (PIO)
//
// One PIO state machine per pad: pad 0 uses the joystick A button lines
// (clock on DA-15 pin 2, data on 7), pad 1 the joystick B ones (10 and 14).
// While a pad is stopped its pins belong to SIO, so the analog modes can
// drive them as plain buttons.
//
// Neither format needs the CPU once started. The GamePad Pro frame fits in a
// PIO register and repeats from there. The four Xterminator packets don't, so
// a pair of chained DMA channels per pad loops over them.

#ifndef GRIP_TX_H
#define GRIP_TX_H

#include <stdint.h>
#include <stdbool.h>
#include "grip_xt.h"

#define GRIP_TX_PADS 2

// GamePad Pro clock. Real pads run at 20-25 kHz.
#ifndef GRIP_TX_CLOCK_HZ
#define GRIP_TX_CLOCK_HZ 22500
#endif

// Xterminator: shortest time between two line changes, in microseconds. There
// is a clock edge every two steps, and the lines never stay unchanged for
// longer than 2.25 steps. The Gravis driver gives up after 64 port reads
// without a change, and Linux after 64 us. Too short and slow PCs miss changes.
#ifndef GRIP_TX_XT_STEP_US
#define GRIP_TX_XT_STEP_US 10
#endif

typedef enum {
    GRIP_TX_GPP,    // GamePad Pro
    GRIP_TX_XT,     // Xterminator
} grip_tx_format_t;

typedef struct {
    uint8_t pin_clock;
    uint8_t pin_data;
} grip_tx_pins_t;

// Claim the PIO and DMA resources; check grip_tx_available() for the result.
// Doesn't touch the pins; they must already be SIO outputs.
void grip_tx_init(const grip_tx_pins_t pins[GRIP_TX_PADS]);

bool grip_tx_available(grip_tx_format_t format);

// Send this GamePad Pro frame (see grip_gpp.h) repeatedly, starting the pad or
// switching its format if needed. Call it regularly: a frame that can't be
// queued yet is sent by a later call.
void grip_tx_send(uint8_t pad, uint32_t frame);

// Send these Xterminator packets (see grip_xt.h) repeatedly, starting the pad
// or switching its format if needed. Each packet is replaced on its own, which
// is fine: they carry separate controls and their own CRC.
void grip_tx_send_xt(uint8_t pad, const uint32_t packets[GRIP_XT_PACKETS]);

// Stop transmitting, release both lines and hand the pins back to SIO.
void grip_tx_stop(uint8_t pad);

#endif // GRIP_TX_H
