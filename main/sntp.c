#include "sntp.h"

#include "debug_led.h"
#include "esp_err.h"
#include "esp_netif_sntp.h"
#include "time.h"

esp_err_t init_sntp(void)
{
	esp_sntp_config_t config =
		ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");

	esp_netif_sntp_init(&config);

	// Wait until time is synchronized
	ESP_RETURN_ON_ERROR_LED(esp_netif_sntp_sync_wait(pdMS_TO_TICKS(10000)),
				"SNTP", "Failed to synchronize time");

	time_t now;
	struct tm timeinfo;

	time(&now);
	localtime_r(&now, &timeinfo);

	return ESP_OK;
}
