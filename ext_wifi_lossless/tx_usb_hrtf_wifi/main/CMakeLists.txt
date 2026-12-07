idf_component_register(
    SRCS
        "main.c"
        "usb_descriptors.c"
        "hrtf_engine.c"
        "wifi_tx.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        driver
        esp_timer
        esp_wifi
        esp_netif
        esp_event
        nvs_flash
        lwip
        espressif__usb_device_uac
        espressif__esp-dsp
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    CFG_TUSB_CONFIG_FILE="tusb_config.h"
)
