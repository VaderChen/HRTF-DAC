#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "ring_buffer.h"

typedef struct {
    bool     playing;               // 正在播放 (環形緩衝區已預填)
    uint32_t rate;                  // 來源的取樣率
    uint32_t out_rate;              // I2S 輸出的取樣率
    uint32_t scope_rate;            // hrtf_engine_read_scope() 的取樣率 (44.1 或 48 kHz)
    bool     exact;                 // 立體聲模式且沒有任何換算：取樣率相同、音量 0 dB、寬度、音調與數位增益為預設值
    bool     host_clock;            // 電腦依照板子的時脈傳送，不需重取樣
    float    load_avg, load_peak;   // Core 1 DSP 負載 %
    float    drift_ppm;
    float    level;                 // 平滑後的緩衝水位 (幀)
    uint32_t underruns, overruns;   // USB 端緩衝不足 / 溢出
    uint32_t dma_late;              // I2S 端來不及供應的緩衝數 (會聽到斷音)
    float    gap_max_ms;            // 兩次寫入 I2S 的最長間隔，超過 buffer_ms 必定斷音 (隨 load_peak 歸零)
    float    buffer_ms;             // I2S 緩衝區長度
    uint32_t max_taps;              // 過載保護目前允許的卷積長度
} audio_status_t;

void audio_task_start(ring_t *ring);
void audio_task_get_status(audio_status_t *s, bool reset_peak);
void audio_task_selftest(void);     // 依序播放目前格式每個聲道的測試音
void audio_task_set_output_rate(uint32_t hz);       // 0 = 自動 (與來源相同)，否則為 rc_rates[] 之一；直通 (BYPASS) 時一律與來源相同。任意任務可呼叫
