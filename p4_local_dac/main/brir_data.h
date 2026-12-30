#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "center_eq.h"

// brir_data.bin (由 tools/generate_brir_p4.py 產生) 的存取介面
// 取樣以 20-bit 區塊浮點存放：每 16 個取樣為 1 個 int8 指數 + 40 個位元組的尾數，誤差約 -106 dB (相對該條脈衝響應)
typedef struct {
    float rt60;     // 晚期殘響時間 (秒)
    float rho0;     // 晚期能量密度 (每秒，外插至 t=0，直達音能量 = 1)
    float e_er;     // 早期反射總能量 (相對直達音)
    float e_late;   // 晚期殘響總能量 (相對直達音)
    float hp_hz;    // 晚期殘響的高通頻率 (0 = 不使用；反射的高通已含在資料中)
} brir_room_info_t;

typedef struct {
    uint32_t n_rates, n_profiles, n_rooms, n_ch;
    uint32_t n_top;         // 天花板聲道數；聲道編號接在 n_ch 之後
    uint32_t direct_taps, er_taps, top_er_taps, predelay;
    uint32_t n_sets;        // 早期反射組數：每個 Profile 指定使用其中一組
    uint32_t n_direct;      // 每個取樣率實際存放的直達音條數 (左右鏡像的只存一份)
    const uint8_t *rates, *er_set, *rooms, *center, *toa, *direct_idx, *direct, *er, *er_top;
} brir_data_t;

bool brir_data_open(brir_data_t *d, const uint8_t *blob, size_t len);
int  brir_data_rate_index(const brir_data_t *d, uint32_t fs);
void brir_data_room(const brir_data_t *d, uint32_t profile, uint32_t room, brir_room_info_t *out);
void brir_data_center(const brir_data_t *d, uint32_t profile, center_eq_info_t *out);
float brir_data_toa(const brir_data_t *d, uint32_t profile, uint32_t ch, uint32_t ear);
void brir_data_direct(const brir_data_t *d, uint32_t rate, uint32_t profile, uint32_t ch, uint32_t ear, float *out);
// 天花板聲道 (ch >= n_ch) 的長度為 top_er_taps，其餘為 er_taps
void brir_data_er(const brir_data_t *d, uint32_t rate, uint32_t profile, uint32_t room, uint32_t ch, uint32_t ear, float *out);
