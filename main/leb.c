#include "debug_led.h"
#include "esp_err.h"
#include "leds.h"
#include "rtp.h"
#include "wifi.h"
#include "nvs_flash.h"
#include "sip.h"

#define TAG "LEB"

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
	random_led_strip();

	ESP_LOGI(TAG, "[ 3 ] Initialize NVS and the media adapter");
	ESP_ERROR_CHECK(init_nvs());

	ESP_LOGI(TAG, "[ 4 ] Connect to WiFi");
	char ip_address[16] = { 0 };
	ESP_ERROR_CHECK(init_wifi());
	ESP_ERROR_CHECK(wifi_connect(ip_address));
	ESP_LOGI(TAG, "Got IP: %s", ip_address);

	ESP_LOGI(TAG, "[ 5 ] Initialize RTP socket");
	init_rtp(ip_address);

	sip_client(ip_address);

	// ESP_ERROR_CHECK(init_sip(&s_sip_service));
	// sip_init();
}
