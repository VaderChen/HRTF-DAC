#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "app_config.h"
#include "ring_buffer.h"

#define UAC_ENTITY_INPUT        0x01
#define UAC_ENTITY_FEATURE      0x02
#define UAC_ENTITY_OUTPUT       0x03
#define UAC_ENTITY_CLOCK        0x04

// 請主機配合板子時脈的方式，由設定頁或序列埠的 y 選擇。預設 1 ms。
// Linux 主機 (多數電視) 一次排入的資料不會超過一個回授間隔，間隔越短，能預先排好的聲音越少
typedef enum { USB_SYNC_FB_1MS, USB_SYNC_FB_4MS, USB_SYNC_NONE, USB_SYNC_COUNT } usb_sync_t;     // NONE：不提供回授，由板子重取樣

// 收包時機的診斷，從開始播放起累計。正常時每個微幀 (125 us) 收到一包，間隔全部是 1
#define USB_GAP_MAX 8U
typedef struct {
    uint32_t gap[USB_GAP_MAX + 1U];     // 與前一包相隔幾個微幀；最後一格包含更久的
    uint32_t phase[8];                  // 收到的封包落在 1 ms 內的第幾個微幀
    uint32_t late;                      // 板子太晚準備好接收，錯過下一個微幀
    uint32_t empty;                     // 板子已準備好，但該微幀沒有收到封包
    uint32_t frames;                    // 收到的音訊幀數
} usb_timing_t;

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
uint8_t  usb_audio_sync(void);                   // 目前連線使用的 usb_sync_t
uint8_t  usb_audio_get_sync_setting(void);       // 選擇的 usb_sync_t；改變後由 usb_audio_poll_layout() 重新連線才生效
void     usb_audio_set_sync_setting(uint8_t sync);
const char *usb_audio_sync_name(uint8_t sync);
void     usb_audio_set_enabled(bool on);         // false：保持連線，但丟棄收到的聲音 (改聽 AirPlay 時)
void     usb_audio_set_volume(float db);        // 在板子上調音量：立即生效並通知電腦同步
bool     usb_audio_can_control(void);            // 電腦醒著且已連線，可以送媒體鍵
void     usb_audio_media_key(media_key_t key);   // 按一下電腦的媒體鍵
uint32_t usb_audio_rate(void);
void     usb_audio_set_feedback(uint32_t fs, float corr);    // 請電腦少送 corr 比例的樣本 (0.0001 = 100 ppm)；由 DSP 任務定期呼叫
bool     usb_audio_streaming(void);
void     usb_audio_get_status(usb_audio_status_t *s);
void     usb_audio_get_timing(usb_timing_t *t);
