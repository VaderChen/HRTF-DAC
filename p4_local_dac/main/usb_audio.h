#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "app_config.h"
#include "ring_buffer.h"

#define UAC_ENTITY_INPUT        0x01
#define UAC_ENTITY_FEATURE      0x02
#define UAC_ENTITY_OUTPUT       0x03
#define UAC_ENTITY_CLOCK        0x04

typedef struct {
    bool     mounted, high_speed, streaming;
    bool     switching;             // 正在重新連線以切換聲道格式
    uint8_t  layout;                // hrtf_layout_t：目前對電腦宣告的格式
    uint32_t rate;                  // 主機選擇的取樣率
    float    volume_db;
    bool     mute;
    uint32_t packets, bad_packets;
    uint32_t vol_sent, vol_read;    // 音量通知送出次數、電腦讀取音量次數
} usb_audio_status_t;

void     usb_audio_start(ring_t *ring, uint8_t layout);
void     usb_audio_poll_layout(uint8_t want);   // 由控制任務定期呼叫；格式不同時斷線再以新格式連線
uint8_t  usb_audio_layout(void);
void     usb_audio_set_enabled(bool on);         // false：保持連線，但丟棄收到的聲音 (改聽 AirPlay 時)
void     usb_audio_set_volume(float db);        // 在板子上調音量：立即生效並通知電腦同步
bool     usb_audio_can_control(void);            // 電腦醒著且已連線，可以送媒體鍵
void     usb_audio_media_key(media_key_t key);   // 按一下電腦的媒體鍵
uint32_t usb_audio_rate(void);
void     usb_audio_set_feedback(uint32_t fs, float corr);    // 請電腦少送 corr 比例的樣本 (0.0001 = 100 ppm)；由 DSP 任務定期呼叫
bool     usb_audio_streaming(void);
void     usb_audio_get_status(usb_audio_status_t *s);
