idf_component_register(
    SRCS
        "main.c"
        "usb_descriptors.c"
        "hrtf_engine.c"
        "oled_ui.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        driver
        esp_timer
        espressif__usb_device_uac
        espressif__esp-dsp
)

# 將專案 main/ (自訂 tusb_config.h) 與 usb_device_uac/tusb_uac 加入 TinyUSB 搜尋路徑
idf_component_get_property(tusb_lib espressif__tinyusb COMPONENT_LIB)
idf_component_get_property(uac_dir espressif__usb_device_uac COMPONENT_DIR)
target_include_directories(${tusb_lib} PUBLIC "${CMAKE_CURRENT_LIST_DIR}" "${uac_dir}/tusb_uac")
target_include_directories(${COMPONENT_LIB} PRIVATE "${uac_dir}/tusb_uac")
