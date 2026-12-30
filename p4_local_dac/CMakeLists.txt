cmake_minimum_required(VERSION 3.22)

# fairplay_tables.c 源自 Apple FairPlay，不隨專案散布，由使用者自行處理 (見 README「AirPlay 需要自行準備的檔案」)。
# 沒有這個檔案時放入內容全為 0 的替代檔：USB 功能完整，但 Apple 裝置無法以 AirPlay 連線
set(FAIRPLAY_TABLES "${CMAKE_CURRENT_LIST_DIR}/components/ap2_core/src/fairplay/fairplay_tables.c")
if(NOT EXISTS "${FAIRPLAY_TABLES}")
    configure_file("${CMAKE_CURRENT_LIST_DIR}/main/airplay/fairplay_tables_stub.c.in" "${FAIRPLAY_TABLES}" COPYONLY)
endif()
file(STRINGS "${FAIRPLAY_TABLES}" FAIRPLAY_IS_STUB REGEX "FAIRPLAY_TABLES_STUB")
if(FAIRPLAY_IS_STUB)
    message(WARNING "fairplay_tables.c is a placeholder: USB audio works, but Apple devices cannot connect over AirPlay. See README.md.")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(p4_hrtf_dac)
