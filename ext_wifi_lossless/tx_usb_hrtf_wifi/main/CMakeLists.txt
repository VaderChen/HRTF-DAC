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

idf_component_get_property(tusb_lib espressif__tinyusb COMPONENT_LIB)
idf_component_get_property(uac_dir espressif__usb_device_uac COMPONENT_DIR)
target_include_directories(${tusb_lib} PUBLIC "${CMAKE_CURRENT_LIST_DIR}" "${uac_dir}/tusb_uac")
target_include_directories(${COMPONENT_LIB} PRIVATE "${uac_dir}/tusb_uac")

target_link_options(${COMPONENT_LIB} INTERFACE
    "-Wl,--wrap=tud_audio_get_req_entity_cb"
    "-Wl,--wrap=tud_audio_set_req_entity_cb"
)
