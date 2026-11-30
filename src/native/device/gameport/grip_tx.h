// grip_tx.h - Gravis GrIP transmitter on the game port button lines (PIO)
//
// One PIO state machine per pad: pad 0 uses the joystick A button lines
// (clock on DA-15 pin 2, data on 7), pad 1 the joystick B ones (10 and 14).
// While a pad is stopped its pins belong to SIO, so the analog modes can
// drive them as plain buttons.

#ifndef GRIP_TX_H
#define GRIP_TX_H

#include <stdint.h>
#include <stdbool.h>

#define GRIP_TX_PADS 2

// Real pads run their clock at 20-25 kHz.
#ifndef GRIP_TX_CLOCK_HZ
#define GRIP_TX_CLOCK_HZ 22500
#endif

typedef struct {
    uint8_t pin_clock;
    uint8_t pin_data;
} grip_tx_pins_t;

// Claim the PIO resources. Doesn't touch the pins; they must already be SIO
// outputs. Returns false if no PIO has room, leaving nothing claimed.
bool grip_tx_init(const grip_tx_pins_t pins[GRIP_TX_PADS]);

// Send this frame (see grip_gpp.h) repeatedly, starting the pad if needed.
// Call it regularly: a frame that can't be queued yet is sent by a later call.
void grip_tx_send(uint8_t pad, uint32_t frame);

// Stop transmitting, release both lines and hand the pins back to SIO.
void grip_tx_stop(uint8_t pad);

#endif // GRIP_TX_H
