#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "app_config.h"

// =============================================================================
// 均勻分割頻域卷積 (overlap-save)：最多 11 聲道輸入 -> 雙耳輸出
//   區塊 128、FFT 256 點，額外演算法延遲為 0 (只有區塊本身)
//   1536-tap x 10 ~ 14 條濾波器，運算量約為同長度時域 FIR 的 1/15
//   天花板聲道 (第 8 ~ 11 個輸入) 最長 FC_TOP_PARTS 段
// =============================================================================
#define FC_BLOCK    DSP_BLOCK_FRAMES
#define FC_FFT_N    (2U * FC_BLOCK)
#define FC_SRC      HRTF_DIR_CHANNELS
#define FC_PARTS    HRTF_IR_PARTS
#define FC_SLOTS    HRTF_EAR_CHANNELS
#define FC_TOP_PARTS HRTF_TOP_PARTS

typedef struct { float re, im; } fc_cpx_t;
typedef struct { float lr, li, rr, ri; } fc_bin_t;      // 同一頻點的左右耳係數相鄰存放，減少 cache miss

// 一組完整 BRIR 的頻譜；bin 0 的 im 欄位存放 Nyquist (皆為實數)
typedef struct {
    fc_bin_t h[FC_SLOTS][FC_PARTS][FC_BLOCK];
} fc_bank_t;

// 單一聲道目前使用的濾波器：指向某個 bank 的 h[slot][起始分割]，parts 為需要運算的分割數 (4 的倍數，0 = 靜音)
typedef struct {
    const fc_bin_t (*h)[FC_BLOCK];
    uint32_t parts;
} fc_view_t;

void fc_init(void);
void fc_reset(void);

// 啟用前 n 個聲道；新啟用的聲道先清除歷史資料
void fc_set_sources(uint32_t n);

// 將時域脈衝響應 (長度 parts x FC_BLOCK) 寫入 h[slot][first ..] 的某一耳 (ear: 0=L, 1=R)
void fc_bank_set(fc_bank_t *bank, uint32_t slot, uint32_t first, uint32_t parts, uint32_t ear, const float *taps);

// 處理一個區塊。fade_mask 中的聲道於本區塊內由 cur 線性淡化到 next (無爆音換組)，其餘聲道只算一次
void fc_process(const fc_view_t cur[FC_SRC], const fc_view_t next[FC_SRC], uint32_t fade_mask, uint32_t max_parts,
                const float in[FC_SRC][FC_BLOCK], float *out_l, float *out_r);

// 256 點複數 FFT (正向，結果寫回 x)；公開供測試使用
void fc_fft256(fc_cpx_t *x);
