#include "debug_led.h"
#include "esp_err.h"
#include "led_strip_rmt.h"
#include "led_strip_types.h"
#include "leds.h"
#include "wifi.h"
#include "nvs_flash.h"
#include "udp.h"

#define TAG "LEB"

static led_strip_handle_t led_strip;
static led_strip_config_t strip_config = {
	.strip_gpio_num = 10,
	.max_leds = 50,
};
static led_strip_rmt_config_t rtm_config = {
	.resolution_hz = 10 * 1000 * 1000,
};

static esp_err_t init_nvs()
{
	esp_err_t ret = nvs_flash_init();
	if (ret == ESP_ERR_NVS_NO_FREE_PAGES ||
	    ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
		ESP_RETURN_ON_ERROR_LED(nvs_flash_erase(), TAG,
					"NVS flash erase");
		ESP_RETURN_ON_ERROR_LED(nvs_flash_init(), TAG,
					"NVS flash init");
	}
	ESP_RETURN_ON_ERROR_LED(ret, TAG, "NVS flash init");
	return ret;
}

void app_main(void)
{
	esp_log_level_set("ESP_GMF_TASK", ESP_LOG_WARN);
	esp_log_level_set("ESP_GMF_PORT", ESP_LOG_WARN);

	ESP_LOGI(TAG, "[ 1 ] Initialize debug LED");
	init_debug_leds();
	debug_magenta();

	ESP_LOGI(TAG, "[ 2 ] Initialize LED strip");
	ESP_ERROR_CHECK(init_led_strip());

	ESP_LOGI(TAG, "[ 3 ] Initialize NVS and the media adapter");
	ESP_ERROR_CHECK(init_nvs());

	ESP_LOGI(TAG, "[ 4 ] Connect to WiFi");
	char ip_address[16];
	ESP_ERROR_CHECK(init_wifi());
	ESP_ERROR_CHECK(wifi_connect(ip_address));
	ESP_LOGI(TAG, "Got IP: %s", ip_address);

	udp_client(ip_address);

	// ESP_ERROR_CHECK(init_sip(&s_sip_service));
	// sip_init();
}
