#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app_config.h"
#include "ring_buffer.h"
#include "wifi.h"

// AirPlay 立體聲輸入。第一次啟用時才初始化 Wi-Fi 與收訊引擎 (約 10 MB PSRAM)；
// 停用時結束連線、從 AirPlay 清單移除並中斷 Wi-Fi，只聽 USB 時沒有任何負擔
void     airplay_init(ring_t *ring);
void     airplay_set_active(bool on);           // 由控制任務呼叫，立即返回，其餘在背景進行
uint32_t airplay_rate(void);
bool     airplay_streaming(void);
float    airplay_get_volume(bool *mute);
void     airplay_set_volume(float db);          // 在板子上調整：只改本機，手機上的滑桿不會跟著動
void     airplay_poll(void);                    // 由控制任務定期呼叫：更新能否遙控
bool     airplay_can_control(void);             // 手機已連上，且接受遙控指令
void     airplay_media_key(media_key_t key);
void     airplay_get_wifi(wifi_info_t *w);      // 供畫面顯示
bool     airplay_describe(char *buf, size_t size);      // 狀態文字；從未啟用時回傳 false
