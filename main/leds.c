#include "leds.h"
#include "debug_led.h"
#include "esp_err.h"
#include "esp_random.h"
#include "esp_rom_md5.h"
#include "led_strip.h"
#include "led_strip_types.h"
#include "nvs.h"
#include "sdkconfig.h"
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>

#define TAG "Led Strip"

#define LED_CONTROL_PIN CONFIG_ESP_LED_STRIP_PIN
#define LED_N CONFIG_ESP_LED_STRIP_NUMBER
#define INTENSITY CONFIG_ESP_LED_STRIP_INTENSITY

static led_strip_handle_t s_led_strip;
static nvs_handle_t s_nvs_handle;
static uint8_t s_led_state[LED_N * 3];

esp_err_t init_led_strip()
{
	led_strip_config_t strip_config = {
		.strip_gpio_num = LED_CONTROL_PIN,
		.max_leds = LED_N,
	};
	led_strip_rmt_config_t rtm_config = {
		.resolution_hz = 10 * 1000 * 1000,
	};

	ESP_RETURN_ON_ERROR_LED(led_strip_new_rmt_device(&strip_config,
							 &rtm_config,
							 &s_led_strip),
				TAG, "Creating LED strip device");

	ESP_RETURN_ON_ERROR_LED(led_strip_clear(s_led_strip), TAG, "clear");

	ESP_RETURN_ON_ERROR_LED(nvs_open("led_strip", NVS_READWRITE,
					 &s_nvs_handle),
				TAG, "Opening nvs handle");

	size_t data_size = sizeof(s_led_state);
	if (nvs_get_blob(s_nvs_handle, "strip_status", &s_led_state,
			 &data_size) == ESP_OK) {
		for (int i = 0; i < LED_N; i++) {
			led_strip_set_pixel(
				s_led_strip, i,
				s_led_state[i * 3 + 0] * INTENSITY / 255,
				s_led_state[i * 3 + 1] * INTENSITY / 255,
				s_led_state[i * 3 + 2] * INTENSITY / 255);
		}
		led_strip_refresh(s_led_strip);
	} else {
		random_led_strip();
	}

	return ESP_OK;
}

void random_led_strip()
{
	for (int i = 0; i < LED_N; i++) {
		uint8_t r = esp_random() % 255 + 1;
		uint8_t g = esp_random() % 255 + 1;
		uint8_t b = esp_random() % 255 + 1;
		s_led_state[i * 3 + 0] = r;
		s_led_state[i * 3 + 1] = g;
		s_led_state[i * 3 + 2] = b;

		led_strip_set_pixel(s_led_strip, i, r * INTENSITY / 255,
				    g * INTENSITY / 255, b * INTENSITY / 255);
	}
	led_strip_refresh(s_led_strip);

	nvs_set_blob(s_nvs_handle, "strip_status", &s_led_state,
		     sizeof(s_led_state));
	nvs_commit(s_nvs_handle);
}

typedef struct {
	uint8_t hash[16];
	md5_context_t context;
	uint8_t pointer;
} led_hash_generator_t;

uint8_t led_hash_next(led_hash_generator_t *generator)
{
	if (generator->pointer >= sizeof(generator->hash)) {
		esp_rom_md5_update(&generator->context, generator->hash,
				   sizeof(generator->hash));
		esp_rom_md5_final(generator->hash, &generator->context);
		generator->pointer = 0;
	}

	return generator->hash[generator->pointer++];
}

void led_hash_generator_init(led_hash_generator_t *generator, const void *data,
			     size_t len)
{
	esp_rom_md5_init(&generator->context);
	esp_rom_md5_update(&generator->context, data, len);
	esp_rom_md5_final(generator->hash, &generator->context);
	generator->pointer = 0;
}

void set_leds(const void *data, size_t len, int offset)
{
	led_hash_generator_t generator = { 0 };

	led_hash_generator_init(&generator, data, len);

	for (int i = offset; i < LED_N; i += 5) {
		uint8_t r = led_hash_next(&generator);
		uint8_t g = led_hash_next(&generator);
		uint8_t b = led_hash_next(&generator);
		s_led_state[i * 3 + 0] = r;
		s_led_state[i * 3 + 1] = g;
		s_led_state[i * 3 + 2] = b;

		led_strip_set_pixel(s_led_strip, i, r * INTENSITY / 255,
				    g * INTENSITY / 255, b * INTENSITY / 255);
	}
	led_strip_refresh(s_led_strip);

	nvs_set_blob(s_nvs_handle, "strip_status", &s_led_state,
		     sizeof(s_led_state));
	nvs_commit(s_nvs_handle);
}
