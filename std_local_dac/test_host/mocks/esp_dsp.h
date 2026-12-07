#pragma once
#include "esp_err.h"
#include <stdint.h>
#include <string.h>

#define ESP_ERR_DSP_INVALID_LENGTH    0x7001
#define ESP_ERR_DSP_ARRAY_NOT_ALIGNED 0x7004

typedef struct fir_f32_s {
    float *coeffs;
    float *delay;
    int    N;
    int    pos;
    int    decim;
} fir_f32_t;

// 與 ESP32-S3 esp-dsp dsps_fir_init_f32 完全一致：檢查 N % 4 == 0 與 16-byte 對齊
static inline esp_err_t dsps_fir_init_f32(fir_f32_t *fir, float *coeffs, float *delay, int N)
{
    if (N <= 0 || (N % 4) != 0) {
        return ESP_ERR_DSP_INVALID_LENGTH;
    }
    if ((((uintptr_t)coeffs) & 0x0fU) != 0U || (((uintptr_t)delay) & 0x0fU) != 0U) {
        return ESP_ERR_DSP_ARRAY_NOT_ALIGNED;
    }
    fir->coeffs = coeffs;
    fir->delay  = delay;
    fir->N      = N;
    fir->pos    = 0;
    fir->decim  = 1;
    memset(delay, 0, (size_t)(N + 4) * sizeof(float));
    return ESP_OK;
}

// 與 ESP32-S3 esp-dsp dsps_fir_f32_ansi.c / dsps_fir_f32_aes3.S 完全位元一致之環形順向掃描實作
static inline esp_err_t dsps_fir_f32(fir_f32_t *fir, const float *input, float *output, int len)
{
    if ((fir->N % 4) != 0 || (((uintptr_t)fir->coeffs) & 0x0fU) != 0U || (((uintptr_t)fir->delay) & 0x0fU) != 0U) {
        return ESP_ERR_DSP_ARRAY_NOT_ALIGNED;
    }
    for (int i = 0; i < len; i++) {
        float acc = 0.0f;
        int coeff_pos = 0;
        fir->delay[fir->pos] = input[i];
        fir->pos++;
        if (fir->pos >= fir->N) {
            fir->pos = 0;
        }
        for (int n = fir->pos; n < fir->N; n++) {
            acc += fir->coeffs[coeff_pos++] * fir->delay[n];
        }
        for (int n = 0; n < fir->pos; n++) {
            acc += fir->coeffs[coeff_pos++] * fir->delay[n];
        }
        output[i] = acc;
    }
    return ESP_OK;
}

static inline esp_err_t dsps_add_f32(const float *in1, const float *in2, float *out,
                                     int len, int step1, int step2, int step_out)
{
    for (int i = 0; i < len; i++) {
        out[i * step_out] = in1[i * step1] + in2[i * step2];
    }
    return ESP_OK;
}
