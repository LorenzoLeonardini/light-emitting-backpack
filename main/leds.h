#pragma once

#include "esp_err.h"

esp_err_t init_led_strip();
void random_led_strip();
void set_leds(const void *data, size_t len, int offset);
