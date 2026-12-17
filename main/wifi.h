#pragma once

#include "esp_err.h"

esp_err_t init_wifi(void);
esp_err_t wifi_connect(char ip[16]);
