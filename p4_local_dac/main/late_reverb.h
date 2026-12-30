#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "app_config.h"

// =============================================================================
// 晚期殘響：16 線正交 FDN (Hadamard) + 頻率相關衰減 + 擴散場雙耳相干度整形
//   早期反射 (0-32 ms) 由 BRIR 卷積提供，本模組從約 24 ms 起接手尾段
//   輸出的左右耳相干度為 1 / (1 + (f/400Hz)^4)，與 KEMAR 擴散場實測曲線相符：
//   低頻同相 (不發虛)、高頻去相關 (包圍感)
// =============================================================================
void late_reverb_init(void);
void late_reverb_reset(void);

// rt60：中低頻殘響時間 (秒)；rho0：t=0 的能量密度 (每秒，直達音能量 = 1)；level：額外線性增益；hp_hz：高通頻率，0 = 不使用
void late_reverb_config(uint32_t fs, float rt60, float rho0, float level, float hp_hz);

bool late_reverb_active(void);          // false：已關閉且淡出完畢，不需呼叫 late_reverb_process

// bus：FL, FR, SL, SR 四個注入匯流排；結果累加到 out_l / out_r
void late_reverb_process(const float bus[4][DSP_BLOCK_FRAMES], float *out_l, float *out_r);
