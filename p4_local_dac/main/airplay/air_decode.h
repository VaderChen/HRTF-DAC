#pragma once

#include "air_rules.h"

#define AIR_PCM_MAX_BYTES (1024U * 2U * 4U)     // 一個封包解碼後的最大長度

typedef struct {
    air_format_t fmt;
    void        *h;
    uint32_t     bits, channels;                // 最近一次解碼結果
} air_decoder_t;

void air_decoder_close(air_decoder_t *d);
void air_decoder_reset(air_decoder_t *d);       // 跳過封包之後呼叫，清除前後封包的重疊狀態
// 解碼一個封包，回傳幀數，失敗時為 0。格式與上次不同時自動重新開啟。
// au 前方必須保留 7 位元組可寫空間 (AAC 需要加上 ADTS 檔頭)
uint32_t air_decoder_run(air_decoder_t *d, const air_format_t *fmt, uint8_t *au, uint32_t len, uint8_t *pcm, uint32_t cap);
