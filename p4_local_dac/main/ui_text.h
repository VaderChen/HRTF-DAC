#pragma once

#include <stdint.h>

#define UI_THEME_DEFAULT 2U     // 深邃
#define UI_BRIGHT_MIN     10U   // 背光百分比；再低可能看不到畫面，就無法調回來
#define UI_BRIGHT_DEFAULT 80U
#define UI_BOOSTS         3U    // 數位增益：原始、+3 dB、+6 dB
#define UI_SYNCS          3U    // USB 時脈配合：每 1 ms、每 4 ms、取消，順序同 usb_sync_t

// 畫面文字：每列一個項目、每欄一種語言 (內容在 ui_text.c)。
// 修改文字、新增語言或改變項目的字級後，請執行 tools/generate_ui_font.py 更新字型 (每種字級只含用到的字)
typedef enum {
    LANG_EN = 0, LANG_ZH_TW, LANG_ZH_CN, LANG_JA, LANG_KO, LANG_DE, LANG_FR, LANG_ES,
    LANG_COUNT
} ui_lang_t;

typedef enum {
    T_LANG_NAME = 0,
    T_INPUT, T_TOP, T_OUTPUT, T_MODE, T_BYPASS, T_STEREO, T_PROFILE, T_VOLUME, T_MUTE,
    T_VIS_SPECTRUM, T_VIS_WAVE, T_VIS_FIELD, T_VIS_PHASE, T_VIS_CASSETTE, T_VIS_VINYL,
    T_MAIN, T_TUNE, T_LANGUAGE, T_COLOR, T_ROTATION, T_ROT_STD, T_BRIGHTNESS, T_OUT_RATE, T_AUTO, T_RATE_X2, T_RATE_X4, T_BOOST, T_ORIGINAL,
    T_SYNC, T_SYNC_0, T_SYNC_LAST = T_SYNC_0 + UI_SYNCS - 1,
    T_THEME_0, T_THEME_LAST = T_THEME_0 + 5,            // 明亮、自然、深邃、舒適、霓虹、極客，順序同 ui_screen.c 的 s_themes
    T_PROFILE_0, T_PROFILE_LAST = T_PROFILE_0 + 5,      // 順序同 hrtf_profile_t
    T_ROOM, T_ROOM_0, T_ROOM_LAST = T_ROOM_0 + 3,       // 順序同 hrtf_room_t
    T_AMBIENCE, T_HEAD, T_HEIGHT, T_WIDTH, T_CENTER, T_SURROUND, T_LFE, T_BASS, T_TREBLE, T_RESET,
    T_SWITCHING, T_NO_USB, T_NO_WIFI, T_NEED_HS, T_MUTED_PC,
    T_DRIFT, T_LIMITER, T_DROPOUTS,
    T_WIFI_SETUP, T_WIFI_SCAN, T_WIFI_FAILED, T_WIFI_NETWORK, T_WIFI_PASSWORD, T_WIFI_CONNECTING, T_WIFI_CONNECTED, T_WIFI_CHOOSE,
    T_WIFI_NO_RADIO, T_WIFI_RESTART,
    T_COUNT
} ui_text_id_t;

const char *ui_text(uint32_t lang, uint32_t id);
