idf_component_register(SRCS "leb.c" "debug_led.c" "wifi.c" "leds.c" "udp.c" "picohttpparser.c" "utils.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp_wifi esp_netif nvs_flash esp_driver_gpio
                       esp_driver_ledc)
