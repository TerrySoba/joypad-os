// wii_classic_host.h - Wii Classic Controllers, one player per I2C port
//
// Reads a Classic Controller or Classic Controller Pro on each port. All of
// them use address 0x52, so every port needs its own I2C bus. Other Wii
// accessories are ignored.
//
// Unlike wii_ext_host.c (one player, optional dual Nunchuck), this driver
//   - makes each port a separate player and reports when it's unplugged
//   - never waits for an empty port, so it can share a loop with Bluetooth
//   - reports continuously, so the router's hold hotkeys work
//   - has no hotkeys of its own
//
// Don't use both drivers in one app: they share the 0xC0 device addresses.

#ifndef WII_CLASSIC_HOST_H
#define WII_CLASSIC_HOST_H

#include <stdint.h>
#include "core/input_interface.h"

#define WII_CLASSIC_MAX_PORTS 2

// Some third-party controllers fail above 200 kHz, and 100 kHz copes better
// with long cables.
#ifndef WII_CLASSIC_I2C_HZ
#define WII_CLASSIC_I2C_HZ 100000
#endif

typedef struct {
    uint8_t bus;        // Hardware I2C bus (0 or 1). Must match the pins.
    uint8_t sda_pin;
    uint8_t scl_pin;
} wii_classic_port_config_t;

// Call from app_init(). The controllers themselves can be plugged in any time.
void wii_classic_host_init(const wii_classic_port_config_t* configs, uint8_t count);

// Number of Classic Controllers plugged in
uint8_t wii_classic_host_get_count(void);

extern const InputInterface wii_classic_input_interface;

#endif // WII_CLASSIC_HOST_H
