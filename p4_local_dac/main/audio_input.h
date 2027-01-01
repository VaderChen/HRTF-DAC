#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "app_config.h"
#include "ring_buffer.h"

// 聲音來源：USB 或 AirPlay，依 hrtf_params_t 的 layout 切換。DSP、畫面與指令只透過這裡取得來源的狀態
#define VOLUME_MIN_DB (-60.0f)      // 等同靜音

void     audio_input_start(ring_t *ring, uint8_t layout);
void     audio_input_poll(uint8_t layout);          // 由控制任務定期呼叫：來源或 USB 格式不同時切換
uint8_t  audio_input_layout(void);                  // 目前的 hrtf_layout_t
uint32_t audio_input_rate(void);
bool     audio_input_streaming(void);
uint8_t  audio_input_sync(void);                    // usb_sync_t；AirPlay 沒有回授，等同 USB_SYNC_NONE
void     audio_input_set_feedback(uint32_t fs, float corr);    // DSP 任務回報時脈差，USB 來源會請電腦調整傳送速度

// 播放控制：USB 是電腦的媒體鍵，AirPlay 是送回手機的遙控指令
bool     audio_input_can_control(void);
void     audio_input_media_key(media_key_t key);

// 音量屬於目前的來源：USB 與電腦同步，AirPlay 由手機設定
void     audio_input_set_volume(float db);          // 在板子上調整
float    audio_input_get_volume(bool *mute);
void     audio_input_apply_volume(void);            // 來源的音量改變時呼叫
