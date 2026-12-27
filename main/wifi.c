#include "wifi.h"
#include "debug_led.h"

#include "esp_err.h"
#include "esp_event.h"
#include "esp_event_base.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_ip_addr.h"
#include "esp_netif_types.h"
#include "esp_service.h"
#include "esp_config_storage.h"
#include "esp_wifi.h"
#include "esp_wifi_service.h"
#include "esp_wifi_service_profile_mgr.h"
#include "esp_wifi_service_selector.h"
#include "esp_wifi_types_generic.h"
#include "freertos/idf_additions.h"
#include "esp_eap_client.h"
#include "freertos/projdefs.h"
#include "portmacro.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ESP_WIFI_SSID CONFIG_ESP_WIFI_SSID
#define ESP_WIFI_PASS CONFIG_ESP_WIFI_PASSWORD
#define ESP_MAXIMUM_RETRY CONFIG_ESP_MAXIMUM_RETRY

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT BIT1

#define TAG "WiFi"

#define WIFI_GOT_IP_BIT BIT0
EventGroupHandle_t s_wifi_event_group;

static esp_config_storage_t s_wifi_store;
static esp_wifi_service_profile_mgr_t s_wifi_profiles;
static esp_wifi_service_t *s_wifi_service;

static const esp_wifi_service_selector_cfg_t s_selector_cfg = {
	.triggers_mask = ESP_WIFI_SERVICE_SELECTOR_TRIGGER_PROBE_FAILED,
};

esp_err_t init_wifi(void)
{
	s_wifi_event_group = xEventGroupCreate();

	ESP_RETURN_ON_ERROR_LED(esp_netif_init(), TAG, "Init netif");

	static esp_config_storage_nvs_t nvs_cfg = {
		.nvs_namespace = "sip_wifi",
		.key_primary = "prof_p",
		.key_backup = "prof_b",
	};
	ESP_RETURN_ON_ERROR_LED(esp_config_storage_init_nvs(&nvs_cfg,
							    &s_wifi_store),
				TAG, "Init WiFi store");

	esp_wifi_service_profile_mgr_cfg_t profile_cfg = {
		.max_profiles = 4, .storage = s_wifi_store
	};
	ESP_RETURN_ON_ERROR_LED(esp_wifi_service_profile_mgr_init(
					&profile_cfg, &s_wifi_profiles),
				TAG, "Init profiles");

	esp_wifi_service_config_t wifi_cfg = {
		.name = "sip_wifi",
		.profile_manager = s_wifi_profiles,
		.selector_policy = &s_selector_cfg,
	};
	ESP_RETURN_ON_ERROR_LED(esp_wifi_service_create(&wifi_cfg,
							&s_wifi_service),
				TAG, "Create WiFi service");

	return esp_service_start(ESP_SERVICE_BASE(s_wifi_service));
}

static void wifi_ip_event_handler(void *arg, esp_event_base_t event_base,
				  int32_t event_id, void *event_data)
{
	char *ip = (char *)arg;

	if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
		ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;

		if (ip[0] != '\0') {
			// there already is an existing IP address
			// this should mean we lost WiFi connection and
			// reconnected
			// assert the IP address didn't change, otherwise the
			// whole SIP session is broken
			// if the assert fails, ESP32 crashes and resets. it's
			// not ideal, I should find a better way to handle this,
			// but it works :)
			// TODO
			char tmp[16];
			snprintf(tmp, 16, IPSTR, IP2STR(&event->ip_info.ip));
			assert(strcmp(tmp, ip) == 0);
		}
		snprintf(ip, 16, IPSTR, IP2STR(&event->ip_info.ip));
		xEventGroupSetBits(s_wifi_event_group, WIFI_GOT_IP_BIT);
	} else if (event_base == WIFI_EVENT &&
		   event_id == WIFI_EVENT_STA_DISCONNECTED) {
		xEventGroupClearBits(s_wifi_event_group, WIFI_GOT_IP_BIT);
		// attempt reconnection
		esp_wifi_connect();
	}
}

esp_err_t wifi_connect(char ip[16])
{
	if (s_wifi_service == NULL) {
		return ESP_ERR_INVALID_STATE;
	}

	esp_err_t ret = ESP_FAIL;
	debug_blue();

	ESP_RETURN_ON_ERROR_LED(
		esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
					   &wifi_ip_event_handler, ip),
		TAG, "Register WiFi event handler");
	ESP_RETURN_ON_ERROR_LED(esp_event_handler_register(
					WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED,
					&wifi_ip_event_handler, ip),
				TAG, "Register WiFi event handler");

	/* WPA3-Enterprise setup */
	ESP_RETURN_ON_ERROR_LED(
		esp_eap_client_set_identity((const unsigned char *)ESP_WIFI_SSID,
					    strlen(ESP_WIFI_SSID)),
		TAG, "Set EAP identity");
	ESP_RETURN_ON_ERROR_LED(
		esp_eap_client_set_username((const unsigned char *)ESP_WIFI_SSID,
					    strlen(ESP_WIFI_SSID)),
		TAG, "Set EAP username");
	ESP_RETURN_ON_ERROR_LED(
		esp_eap_client_set_password((const unsigned char *)ESP_WIFI_PASS,
					    strlen(ESP_WIFI_PASS)),
		TAG, "Set EAP password");
	ESP_RETURN_ON_ERROR_LED(esp_wifi_sta_enterprise_enable(),
				TAG, "Enable WPA Enterprise");

	for (int attempt = 1; attempt <= ESP_MAXIMUM_RETRY; attempt++) {
			ESP_LOGI(TAG, "Connecting to WiFi SSID:%s (attempt %d/%d)",
				 ESP_WIFI_SSID, attempt, ESP_MAXIMUM_RETRY);
			ret = esp_wifi_service_request_connect(
				s_wifi_service, ESP_WIFI_SSID, "", 10, 10);
		if (ret == ESP_OK) {
			ESP_LOGI(TAG, "WiFi connected");

			xEventGroupWaitBits(s_wifi_event_group, WIFI_GOT_IP_BIT,
					    pdFAIL, pdFALSE, portMAX_DELAY);

			debug_off();
			return ret;
		}
		ESP_LOGW(TAG, "WiFi attempt %d/%d failed: %s", attempt,
			 ESP_MAXIMUM_RETRY, esp_err_to_name(ret));
	}

	ESP_LOGE(TAG, "WiFi connect failed (%s)", esp_err_to_name(ret));

	debug_red();
	return ret;
}
