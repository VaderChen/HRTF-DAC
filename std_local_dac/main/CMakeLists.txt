idf_component_register(
    SRCS
        "main.c"
        "usb_descriptors.c"
        "hrtf_engine.c"
        "drift_comp.c"
        "oled_ui.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        driver
        esp_timer
        espressif__usb_device_uac
        espressif__esp-dsp
    PRIV_REQUIRES
        app_update
        esp_psram
        esp_mm
)

# 將專案 main/ (自訂 tusb_config.h) 與 usb_device_uac/tusb_uac 加入 TinyUSB 搜尋路徑
idf_component_get_property(tusb_lib espressif__tinyusb COMPONENT_LIB)
idf_component_get_property(uac_dir espressif__usb_device_uac COMPONENT_DIR)
target_include_directories(${tusb_lib} PUBLIC "${CMAKE_CURRENT_LIST_DIR}" "${uac_dir}/tusb_uac")
target_include_directories(${COMPONENT_LIB} PRIVATE "${uac_dir}/tusb_uac")

# 攔截 UAC2 Clock Entity 控制請求，啟用 44.1 kHz / 48 kHz 雙取樣率動態切換
target_link_options(${COMPONENT_LIB} INTERFACE
    "-Wl,--wrap=tud_audio_get_req_entity_cb"
    "-Wl,--wrap=tud_audio_set_req_entity_cb"
)

# ESP32-S3 OTG FS 僅 256 words DFIFO：TinyUSB 為 600 bytes ISO OUT 配置 RX FIFO 會失敗且被忽略，
# 攔截 usbd_edpt_iso_alloc 改配單封包大小 (詳見 main.c)，否則所有 5.1 音訊封包都會被丟棄
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=usbd_edpt_iso_alloc")

# usb_device_uac 每 ms 固定讀 44 幀 (44100/1000 取整)，44.1 kHz 時每秒少讀 100 幀造成週期性斷音；
# 攔截 tud_audio_n_read 改為讀出 FIFO 內全部可用整幀 (詳見 main.c)
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=tud_audio_n_read")

# OLED 驅動晶片選擇：預設 SSD1306；CMake 參數 -DOLED_DRIVER=SH1106
# (PlatformIO 環境 arduino_nano_esp32_sh1106) 切換為 SH1106
if(DEFINED OLED_DRIVER AND OLED_DRIVER STREQUAL "SH1106")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE OLED_DRIVER_SH1106=1)
    message(STATUS "std_local_dac: OLED driver = SH1106")
else()
    message(STATUS "std_local_dac: OLED driver = SSD1306 (default)")
endif()

# 音訊輸出方式：預設 PCM5102A 外接 I2S DAC；CMake 參數 -DAUDIO_OUTPUT=PDM
# (PlatformIO 環境 arduino_nano_esp32_pdm / arduino_nano_esp32_sh1106_pdm) 改為 Nano 直接 PDM 輸出
if(DEFINED AUDIO_OUTPUT AND AUDIO_OUTPUT STREQUAL "PDM")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE AUDIO_OUT_PDM=1)
    message(STATUS "std_local_dac: audio output = Nano PDM (no external DAC)")
else()
    message(STATUS "std_local_dac: audio output = PCM5102A I2S DAC (default)")
endif()
