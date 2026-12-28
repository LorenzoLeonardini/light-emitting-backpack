#include "http.h"

#include "sdkconfig.h"
#include <sys/param.h>
#include "esp_log.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"

#define MAX_HTTP_RECV_BUFFER 512
#define MAX_HTTP_OUTPUT_BUFFER 2048
static const char *TAG = "HTTP_CLIENT";

void https_with_url(int expiration, int call_count)
{
	esp_http_client_config_t config = {
		.url = CONFIG_ESP_LEB_WEBSITE_BACKDOOR_ENDPOINT,
		.method = HTTP_METHOD_POST,
		.crt_bundle_attach = esp_crt_bundle_attach,
		.timeout_ms = 5000,
	};
	esp_http_client_handle_t client = esp_http_client_init(&config);

	esp_http_client_set_header(client, "Content-Type", "application/json");

	char body[50];
	snprintf(body, sizeof(body), "{\"exp\": %d, \"calls\": %d}", expiration,
		 call_count);
	esp_http_client_set_post_field(client, body, strlen(body));

	esp_err_t err = esp_http_client_perform(client);

	if (err == ESP_OK) {
		ESP_LOGI(TAG, "HTTPS Status = %d, content_length = %" PRId64,
			 esp_http_client_get_status_code(client),
			 esp_http_client_get_content_length(client));
	} else {
		ESP_LOGE(TAG, "Error perform http request %s",
			 esp_err_to_name(err));
	}
	esp_http_client_cleanup(client);
}
