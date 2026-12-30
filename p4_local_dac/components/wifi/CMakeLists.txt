idf_component_register(SRCS "wifi.c" "portal.c" "portal_text.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_common
                       PRIV_REQUIRES esp_wifi esp_netif esp_event esp_http_server esp_hw_support esp_timer
                                     lwip helpers settings espressif__esp_hosted)
