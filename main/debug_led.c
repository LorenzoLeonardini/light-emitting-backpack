#include "debug_led.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_err.h"

#define TAG "Debug LED"

esp_err_t init_debug_leds(void)
{
	ESP_RETURN_ON_ERROR(gpio_reset_pin(DEBUG_LED_R), TAG, "GPIO reset pin");
	ESP_RETURN_ON_ERROR(gpio_reset_pin(DEBUG_LED_G), TAG, "GPIO reset pin");
	ESP_RETURN_ON_ERROR(gpio_reset_pin(DEBUG_LED_B), TAG, "GPIO reset pin");
	ESP_RETURN_ON_ERROR(gpio_reset_pin(DEBUG_LED), TAG, "GPIO reset pin");

	ESP_RETURN_ON_ERROR(gpio_set_direction(DEBUG_LED_R, GPIO_MODE_OUTPUT),
			    TAG, "GPIO set direction");
	ESP_RETURN_ON_ERROR(gpio_set_direction(DEBUG_LED_G, GPIO_MODE_OUTPUT),
			    TAG, "GPIO set direction");
	ESP_RETURN_ON_ERROR(gpio_set_direction(DEBUG_LED_B, GPIO_MODE_OUTPUT),
			    TAG, "GPIO set direction");
	ESP_RETURN_ON_ERROR(gpio_set_direction(DEBUG_LED, GPIO_MODE_OUTPUT),
			    TAG, "GPIO set direction");

	ledc_timer_config_t timer_config = {
		.speed_mode = LEDC_LOW_SPEED_MODE,
		.duty_resolution = LEDC_TIMER_13_BIT,
		.timer_num = LEDC_TIMER_0,
		.freq_hz = 400,
		.clk_cfg = LEDC_AUTO_CLK,
	};
	ESP_RETURN_ON_ERROR(ledc_timer_config(&timer_config), TAG,
			    "LED timer config");

	// red
	ledc_channel_config_t ledc_channel = { .speed_mode =
						       LEDC_LOW_SPEED_MODE,
					       .channel = LEDC_CHANNEL_0,
					       .timer_sel = LEDC_TIMER_0,
					       .gpio_num = DEBUG_LED_R,
					       .duty = 0,
					       .hpoint = 0 };
	ESP_RETURN_ON_ERROR(ledc_channel_config(&ledc_channel), TAG,
			    "LED channel config");

	// green
	ledc_channel.channel = LEDC_CHANNEL_1;
	ledc_channel.gpio_num = DEBUG_LED_G;
	ESP_RETURN_ON_ERROR(ledc_channel_config(&ledc_channel), TAG,
			    "LED channel config");

	// blue
	ledc_channel.channel = LEDC_CHANNEL_2;
	ledc_channel.gpio_num = DEBUG_LED_B;
	ESP_RETURN_ON_ERROR(ledc_channel_config(&ledc_channel), TAG,
			    "LED channel config");

	ESP_RETURN_ON_ERROR(ledc_fade_func_install(0), TAG,
			    "LED fade func install");

	debug_off();

	return ESP_OK;
}

void debug_red(void)
{
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 1 << 13);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2, 1 << 13);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2);
}

void debug_magenta(void)
{
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 1 << 13);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2, 0);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2);
}

void debug_green(void)
{
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 1 << 13);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 0);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2, 1 << 13);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2);
}

void debug_blue(void)
{
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 1 << 13);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 1 << 13);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2, 0);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2);
}

void debug_orange(void)
{
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 0);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2, 1 << 13);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2);
}

void _pulse(int channel)
{
	ledc_set_fade_time_and_start(LEDC_LOW_SPEED_MODE, channel, 0, 500,
				     LEDC_FADE_WAIT_DONE);
	ledc_set_fade_time_and_start(LEDC_LOW_SPEED_MODE, channel, 1 << 13, 500,
				     LEDC_FADE_WAIT_DONE);
}

void pulse_red(void)
{
	_pulse(LEDC_CHANNEL_0);
}

void pulse_green(void)
{
	_pulse(LEDC_CHANNEL_1);
}

void pulse_blue(void)
{
	_pulse(LEDC_CHANNEL_2);
}

void pulse_orange(void)
{
	ledc_set_fade_time_and_start(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0,
				     500, LEDC_FADE_NO_WAIT);
	ledc_set_fade_time_and_start(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 0,
				     500, LEDC_FADE_NO_WAIT);

	ledc_fade_start(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0,
			LEDC_FADE_WAIT_DONE);
	ledc_fade_start(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1,
			LEDC_FADE_WAIT_DONE);

	ledc_set_fade_time_and_start(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0,
				     1 << 13, 500, LEDC_FADE_NO_WAIT);
	ledc_set_fade_time_and_start(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1,
				     1 << 13, 500, LEDC_FADE_NO_WAIT);

	ledc_fade_start(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0,
			LEDC_FADE_WAIT_DONE);
	ledc_fade_start(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1,
			LEDC_FADE_WAIT_DONE);
}

void stop_pulse_red(void)
{
	ledc_fade_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

void stop_pulse_green(void)
{
	ledc_fade_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
}

void stop_pulse_blue(void)
{
	ledc_fade_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2);
}

void stop_pulse_orange(void)
{
	ledc_fade_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
	ledc_fade_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
}

void debug_on(void)
{
	gpio_set_level(DEBUG_LED, 1);
}

void debug_off(void)
{
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 1 << 13);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 1 << 13);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
	ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2, 1 << 13);
	ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2);
	gpio_set_level(DEBUG_LED, 0);
}
