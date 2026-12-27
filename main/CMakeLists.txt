idf_component_register(SRCS
                          "debug_led.c"
                          "leb.c"
                          "leds.c"
                          "picohttpparser.c"
                          "rtp.c"
                          "sdp.c"
                          "sip.c"
                          "utils.c"
                          "wifi.c"
                       INCLUDE_DIRS "."
                       REQUIRES
                          esp_driver_gpio
                          esp_netif
                          esp_wifi
                          nvs_flash
                          wpa_supplicant
                       esp_driver_ledc
                       EMBED_FILES "press_a_number.ulaw")
