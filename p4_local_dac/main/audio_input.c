#include "audio_input.h"

#include <stdatomic.h>
#include "airplay.h"
#include "freertos/FreeRTOS.h"
#include "hrtf_engine.h"
#include "usb_audio.h"

static _Atomic bool s_air;
static uint8_t      s_usb_layout = HRTF_LAYOUT_51;      // 改聽 AirPlay 時，USB 維持原本的格式
static portMUX_TYPE s_volume_mux = portMUX_INITIALIZER_UNLOCKED;

uint8_t  audio_input_layout(void)    { return atomic_load(&s_air) ? HRTF_LAYOUT_AIRPLAY : usb_audio_layout(); }
uint32_t audio_input_rate(void)      { return atomic_load(&s_air) ? airplay_rate() : usb_audio_rate(); }
bool     audio_input_streaming(void) { return atomic_load(&s_air) ? airplay_streaming() : usb_audio_streaming(); }

uint8_t  audio_input_sync(void)      { return atomic_load(&s_air) ? USB_SYNC_NONE : usb_audio_sync(); }

void audio_input_set_feedback(uint32_t fs, float corr)
{
    if (!atomic_load(&s_air)) {
        usb_audio_set_feedback(fs, corr);
    }
}

bool     audio_input_can_control(void) { return atomic_load(&s_air) ? airplay_can_control() : usb_audio_can_control(); }

void audio_input_media_key(media_key_t key)
{
    if (atomic_load(&s_air)) {
        airplay_media_key(key);
    } else {
        usb_audio_media_key(key);
    }
}

float audio_input_get_volume(bool *mute)
{
    if (atomic_load(&s_air)) {
        return airplay_get_volume(mute);
    }
    usb_audio_status_t u;
    usb_audio_get_status(&u);
    *mute = u.mute;
    return u.volume_db;
}

void audio_input_set_volume(float db)
{
    if (atomic_load(&s_air)) {
        airplay_set_volume(db);
    } else {
        usb_audio_set_volume(db);
    }
}

// 讀取與套用不可分開：兩個來源的任務可能同時呼叫，最後套用的必須是目前來源的音量
void audio_input_apply_volume(void)
{
    taskENTER_CRITICAL(&s_volume_mux);
    bool mute;
    const float db = audio_input_get_volume(&mute);
    hrtf_engine_set_host_volume(db, mute || db <= VOLUME_MIN_DB);
    taskEXIT_CRITICAL(&s_volume_mux);
}

// ring 只允許一個寫入端：先停止舊來源才啟動新來源。控制任務、USB 中斷與 AirPlay 播放任務都在 Core 0，
// 且控制任務的優先權最低，因此執行到這裡時，另外兩者都不在寫入途中
void audio_input_poll(uint8_t layout)
{
    const bool air = layout == HRTF_LAYOUT_AIRPLAY;
    if (!air) {
        s_usb_layout = layout;
    }
    if (air != atomic_load(&s_air)) {
        if (air) usb_audio_set_enabled(false);
        else     airplay_set_active(false);
        atomic_store(&s_air, air);
        audio_input_apply_volume();
        if (air) airplay_set_active(true);
        else     usb_audio_set_enabled(true);
    }
    usb_audio_poll_layout(s_usb_layout);
    if (air) {
        airplay_poll();
    }
}

void audio_input_start(ring_t *ring, uint8_t layout)
{
    if (layout < HRTF_LAYOUT_USB_COUNT) {
        s_usb_layout = layout;
    }
    airplay_init(ring);
    usb_audio_start(ring, s_usb_layout);
    audio_input_apply_volume();
}
