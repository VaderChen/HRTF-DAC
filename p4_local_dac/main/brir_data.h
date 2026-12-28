#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// brir_data.bin (由 tools/generate_brir_p4.py 產生) 的存取介面
typedef struct {
    float rt60;     // 晚期殘響時間 (秒)
    float rho0;     // 晚期能量密度 (每秒，外插至 t=0，直達音能量 = 1)
    float e_er;     // 早期反射總能量 (相對直達音)
    float e_late;   // 晚期殘響總能量 (相對直達音)
} brir_room_info_t;

typedef struct {
    uint32_t n_rates, n_profiles, n_rooms, n_ch;
    uint32_t direct_taps, er_taps, predelay;
    uint32_t n_sets;        // 早期反射組數：每個 Profile 指定使用其中一組
    const uint8_t *rates, *er_set, *rooms, *toa, *direct, *er;
} brir_data_t;

bool brir_data_open(brir_data_t *d, const uint8_t *blob, size_t len);
int  brir_data_rate_index(const brir_data_t *d, uint32_t fs);
void brir_data_room(const brir_data_t *d, uint32_t profile, uint32_t room, brir_room_info_t *out);
float brir_data_toa(const brir_data_t *d, uint32_t profile, uint32_t ch, uint32_t ear);
void brir_data_direct(const brir_data_t *d, uint32_t rate, uint32_t profile, uint32_t ch, uint32_t ear, float *out);
void brir_data_er(const brir_data_t *d, uint32_t rate, uint32_t profile, uint32_t room, uint32_t ch, uint32_t ear, float *out);
