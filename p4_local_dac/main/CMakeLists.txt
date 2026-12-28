idf_component_register(
    SRCS
        "main.c"
        "audio_task.c"
        "control.c"
        "usb_audio.c"
        "usb_descriptors.c"
        "ui.c"
        "ui_screen.c"
        "ui_text.c"
        "ui_font.c"
        "ui_vis.c"
        "vis_dsp.c"
        "hrtf_engine.c"
        "fft_conv.c"
        "late_reverb.c"
        "resampler.c"
        "brir_data.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES
        esp_driver_i2s
        esp_driver_uart
        esp_hw_support
        esp_timer
        nvs_flash
    EMBED_FILES "brir_data.bin"
    WHOLE_ARCHIVE       # TinyUSB 回呼只被函式庫引用，需整包連結才不會遺漏
)

# DSP 核心以 -O3 編譯；允許以乘加指令合併運算
set_source_files_properties(hrtf_engine.c fft_conv.c late_reverb.c resampler.c vis_dsp.c ui_vis.c
    PROPERTIES COMPILE_OPTIONS "-O3;-ffast-math;-fno-finite-math-only;-funroll-loops")

# TinyUSB 需要找到本目錄的 tusb_config.h
idf_component_get_property(tusb_lib espressif__tinyusb COMPONENT_LIB)
target_include_directories(${tusb_lib} PUBLIC "${CMAKE_CURRENT_LIST_DIR}")
