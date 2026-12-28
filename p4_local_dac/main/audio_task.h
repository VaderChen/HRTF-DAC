#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "ring_buffer.h"

typedef struct {
    bool     playing;               // 正在播放 USB 音訊 (環形緩衝區已預填)
    uint32_t rate;
    float    load_avg, load_peak;   // Core 1 DSP 負載 %
    float    drift_ppm;
    float    level;                 // 平滑後的緩衝水位 (幀)
    uint32_t underruns, overruns;   // USB 端緩衝不足 / 溢出
    uint32_t dma_late;              // I2S 端來不及供應的緩衝數 (每個 2.7 ms，會聽到斷音)
    float    gap_max_ms;            // 兩次寫入 I2S 的最長間隔，超過 10.7 ms 必定斷音 (隨 load_peak 歸零)
    uint32_t max_taps;              // 過載保護目前允許的卷積長度
} audio_status_t;

void audio_task_start(ring_t *ring);
void audio_task_get_status(audio_status_t *s, bool reset_peak);
void audio_task_selftest(void);     // 依序播放目前格式每個聲道的測試音
