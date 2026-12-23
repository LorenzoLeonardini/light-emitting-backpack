#include "leds.h"
#include "debug_led.h"
#include "esp_err.h"
#include "esp_random.h"
#include "esp_rom_md5.h"
#include "freertos/idf_additions.h"
#include "led_strip.h"
#include "sdkconfig.h"
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>

#define TAG "Led Strip"

#define LED_CONTROL_PIN CONFIG_ESP_LED_STRIP_PIN
#define LED_N CONFIG_ESP_LED_STRIP_NUMBER
#define INTENSITY CONFIG_ESP_LED_STRIP_INTENSITY

static led_strip_handle_t led_strip;

esp_err_t init_led_strip()
{
	led_strip_config_t strip_config = {
		.strip_gpio_num = LED_CONTROL_PIN,
		.max_leds = LED_N,
	};
	led_strip_rmt_config_t rtm_config = {
		.resolution_hz = 10 * 1000 * 1000,
	};

	ESP_RETURN_ON_ERROR_LED(led_strip_new_rmt_device(
					&strip_config, &rtm_config, &led_strip),
				TAG, "Creating LED strip device");

	ESP_RETURN_ON_ERROR_LED(led_strip_clear(led_strip), TAG, "clear");

	for (int j = 0; j < 3; j++) {
		int r = j == 0 ? 1 : 0;
		int g = j == 1 ? 1 : 0;
		int b = j == 2 ? 1 : 0;
		for (int i = 0; i < LED_N; i++) {
			if (i > 2)
				led_strip_set_pixel(led_strip, i - 3, 0, 0, 0);
			if (i > 1)
				led_strip_set_pixel(led_strip, i - 2,
						    r * (INTENSITY / 3),
						    g * (INTENSITY / 3),
						    b * (INTENSITY / 3));
			if (i > 0)
				led_strip_set_pixel(led_strip, i - 1,
						    r * (INTENSITY * 2 / 3),
						    g * (INTENSITY * 2 / 3),
						    b * (INTENSITY * 2 / 3));
			led_strip_set_pixel(led_strip, i, r * INTENSITY,
					    g * INTENSITY, b * INTENSITY);
			led_strip_refresh(led_strip);

			vTaskDelay(10 / portTICK_PERIOD_MS);
		}
		led_strip_clear(led_strip);
	}

	for (int i = 0; i < LED_N; i++) {
		led_strip_set_pixel(led_strip, i, INTENSITY, INTENSITY,
				    INTENSITY);
	}
	led_strip_refresh(led_strip);
	vTaskDelay(1000 / portTICK_PERIOD_MS);

	led_strip_clear(led_strip);

	return ESP_OK;
}

void random_led_strip()
{
	for (int i = 0; i < LED_N; i++) {
		led_strip_set_pixel(led_strip, i,
				    esp_random() % (INTENSITY + 1),
				    esp_random() % (INTENSITY + 1),
				    esp_random() % (INTENSITY + 1));
	}
	led_strip_refresh(led_strip);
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

	return generator->hash[generator->pointer++] * INTENSITY / 255;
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
		led_strip_set_pixel(led_strip, i, led_hash_next(&generator),
				    led_hash_next(&generator),
				    led_hash_next(&generator));
	}
	led_strip_refresh(led_strip);
}
