#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "app_config.h"
#include "ring_buffer.h"

#ifdef __cplusplus
extern "C" {
#endif

// 初始化 10 組 128-tap esp-dsp FIR 濾波器 (FL, FR, FC, SL, SR -> Left / Right)
esp_err_t hrtf_engine_init(void);

// 更新 UAC2 主機端傳來的主音量 (0 ~ 100，對應 -50 ~ 0 dB，0 = 靜音) 與靜音狀態
void hrtf_engine_set_volume(uint32_t volume_percent);
void hrtf_engine_set_mute(bool mute);

// 切換 HRTF 3D 模式 (false) 或傳統 ITU-R BS.775 5.1 降混 Bypass 模式 (true)
void hrtf_engine_set_bypass(bool bypass);
bool hrtf_engine_get_bypass(void);

// 動態調整 LFE 重低音混音增益 (預設 0.7079 = -3.0 dB)
void hrtf_engine_set_lfe_gain(float gain);
float hrtf_engine_get_lfe_gain(void);

// 讀取並重置 6 聲道輸入峰值電平 (線性值 0.0 ~ 1.0，順序：FL, FR, FC, LFE, SL, SR)
void hrtf_engine_get_and_reset_peaks(float out_peaks[AUDIO_IN_CHANNELS]);

// 將 n_frames 筆 5.1 交錯音訊幀即時卷積混音為 2 聲道立體聲 (L, R 交錯 int16_t)
// out_stereo 長度至少需為 n_frames * 2 個 int16_t
// 注意：n_frames 不得超過 DSP_BLOCK_FRAMES
void hrtf_engine_process_block(const audio_frame_51_t *in_51,
                               int16_t *out_stereo,
                               uint32_t n_frames);

#ifdef __cplusplus
}
#endif
