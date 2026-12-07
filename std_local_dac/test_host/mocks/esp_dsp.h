#pragma once
#include "esp_err.h"
#include <string.h>

typedef struct fir_f32_s {
    float *coeffs;
    float *delay;
    int    N;
    int    pos;
    int    decim;
} fir_f32_t;

static inline esp_err_t dsps_fir_init_f32(fir_f32_t *fir, float *coeffs, float *delay, int N)
{
    fir->coeffs = coeffs;
    fir->delay  = delay;
    fir->N      = N;
    fir->pos    = 0;
    fir->decim  = 1;
    memset(delay, 0, (size_t)N * sizeof(float));
    return ESP_OK;
}

static inline esp_err_t dsps_fir_f32(fir_f32_t *fir, const float *input, float *output, int len)
{
    for (int i = 0; i < len; i++) {
        fir->delay[fir->pos] = input[i];
        float acc = 0.0f;
        int idx = fir->pos;
        for (int k = 0; k < fir->N; k++) {
            acc += fir->coeffs[k] * fir->delay[idx];
            idx--;
            if (idx < 0) idx = fir->N - 1;
        }
        output[i] = acc;
        fir->pos++;
        if (fir->pos >= fir->N) fir->pos = 0;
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
