#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// 解碼後的立體聲，依 RTP 時間戳存放 (一幀一格)。封包可以不照順序到達，缺的部分自然是空格。
// 視窗 [base, base + 容量) 內的每一格只對應一個時間戳；離開視窗的格子立即清空，不會讀到上一輪的舊資料。
// 本模組不含鎖，由呼叫端保護。
typedef struct {
    int32_t (*f)[2];        // 32-bit 滿刻度；左聲道最低位元 = 1 表示這一格有資料 (-186 dB，聽不到)
    uint32_t  cap, mask;    // 2 的冪次
    uint32_t  base;
    uint32_t  end;          // 已寫入的最大時間戳 + 1
    bool      empty;        // 尚未寫入任何資料，base 未定
} pcm_store_t;

void pcm_store_init(pcm_store_t *s, int32_t (*mem)[2], uint32_t cap);
void pcm_store_reset(pcm_store_t *s);
void pcm_store_set_base(pcm_store_t *s, uint32_t base);

// src：交錯排列的 PCM，bytes = 每個樣本的位元組數 (2 或 3，小端序)，ch = 1 或 2。回傳實際存入的幀數
uint32_t pcm_store_write(pcm_store_t *s, uint32_t rtp, const uint8_t *src, uint32_t frames, uint32_t bytes, uint32_t ch);

// 讀一幀；沒有資料時回傳 false
static inline bool pcm_store_get(const pcm_store_t *s, uint32_t rtp, int32_t out[2])
{
    if (s->empty || rtp - s->base >= s->cap) {
        return false;
    }
    const int32_t *p = s->f[rtp & s->mask];
    out[0] = p[0];
    out[1] = p[1];
    return (p[0] & 1) != 0;
}
