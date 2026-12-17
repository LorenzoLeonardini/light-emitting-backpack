#pragma once

#include "esp_err.h"
#include "esp_log.h"

#define DEBUG_LED_R 46
#define DEBUG_LED_G 0
#define DEBUG_LED_B 45
#define DEBUG_LED 48

esp_err_t init_debug_leds(void);

void debug_red(void);
void debug_green(void);
void debug_blue(void);
void debug_orange(void);
void debug_magenta(void);

void pulse_red(void);
void pulse_green(void);
void pulse_blue(void);
void pulse_orange(void);

void stop_pulse_red(void);
void stop_pulse_green(void);
void stop_pulse_blue(void);
void stop_pulse_orange(void);

void debug_on(void);
void debug_off(void);

#define ESP_RETURN_ON_ERROR_LED(x, log_tag, format, ...)                   \
	do {                                                               \
		esp_err_t err_rc_ = (x);                                   \
		if (unlikely(err_rc_ != ESP_OK)) {                         \
			ESP_LOGE(log_tag, "%s(%d): " format, __FUNCTION__, \
				 __LINE__, ##__VA_ARGS__);                 \
			debug_red();                                       \
			return err_rc_;                                    \
		}                                                          \
	} while (0)
