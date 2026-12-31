idf_component_register(
    SRCS
        "main.c"
        "audio_task.c"
        "control.c"
        "audio_input.c"
        "usb_audio.c"
        "usb_descriptors.c"
        "ui.c"
        "ui_mem.c"
        "ui_screen.c"
        "ui_text.c"
        "ui_font.c"
        "ui_vis.c"
        "ui_deck.c"
        "ui_wifi_card.c"
        "ui_picker.c"
        "ui_decor.c"
        "vis_dsp.c"
        "hrtf_engine.c"
        "room_tuning.c"
        "center_eq.c"
        "fft_conv.c"
        "late_reverb.c"
        "resampler.c"
        "rate_conv.c"
        "stereo_tone.c"
        "brir_data.c"
        "airplay/airplay.c"
        "airplay/air_decode.c"
        "airplay/air_rules.c"
        "airplay/pcm_store.c"
        "airplay/sound_engine.c"
        "airplay/airplay_identity.c"
    INCLUDE_DIRS "." "airplay"
    PRIV_REQUIRES
        esp_app_format
        esp_driver_i2s
        esp_driver_uart
        esp_hw_support
        esp_timer
        lwip
        nvs_flash
        ap2_core
        apple_clock
        helpers
        settings
        wifi
    EMBED_FILES "brir_data.bin"
    WHOLE_ARCHIVE       # TinyUSB 回呼只被函式庫引用，需整包連結才不會遺漏
)

# DSP 核心以 -O3 編譯；允許以乘加指令合併運算
set_source_files_properties(hrtf_engine.c center_eq.c fft_conv.c late_reverb.c resampler.c rate_conv.c stereo_tone.c vis_dsp.c ui_vis.c ui_deck.c
    PROPERTIES COMPILE_OPTIONS "-O3;-ffast-math;-fno-finite-math-only;-funroll-loops")

# TinyUSB 需要找到本目錄的 tusb_config.h
idf_component_get_property(tusb_lib espressif__tinyusb COMPONENT_LIB)
target_include_directories(${tusb_lib} PUBLIC "${CMAKE_CURRENT_LIST_DIR}")

# AirPlay 協定核心 (ap2_core) 會呼叫 main/airplay 的收訊引擎與裝置識別
idf_component_get_property(ap2_lib ap2_core COMPONENT_LIB)
target_include_directories(${ap2_lib} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/airplay")
target_link_libraries(${ap2_lib} PRIVATE ${COMPONENT_LIB})
