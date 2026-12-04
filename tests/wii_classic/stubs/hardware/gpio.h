// The few GPIO calls wii_classic_host.c uses. Implemented by the test.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#define GPIO_IN  false
#define GPIO_OUT true
void gpio_init(unsigned pin);
void gpio_pull_up(unsigned pin);
bool gpio_get(unsigned pin);
void gpio_set_dir(unsigned pin, bool out);
