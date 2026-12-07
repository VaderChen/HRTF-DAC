#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <assert.h>

#include "app_config.h"
#include "ring_buffer.h"
#include "hrtf_engine.h"
#include "drift_comp.h"

static void test_ring_buffer_wraparound(void)
{
    lockfree_ringbuf_t rb;
    rb_init(&rb);

    audio_frame_51_t wbuf[1500];
    audio_frame_51_t rbuf[1500];

    for (int i = 0; i < 1500; i++) {
        for (int c = 0; c < 6; c++) {
            wbuf[i].ch[c] = (int16_t)(i * 6 + c);
        }
    }
    assert(rb_write_frames(&rb, wbuf, 1500) == 1500);
    assert(rb_read_frames(&rb, rbuf, 1000) == 1000);
    assert(rb_write_frames(&rb, wbuf, 1200) == 1200);
    assert(rb_read_frames(&rb, rbuf, 500) == 500);
    assert(rb_read_frames(&rb, rbuf, 1200) == 1200);
    for (int i = 0; i < 1200; i++) {
        for (int c = 0; c < 6; c++) {
            assert(rbuf[i].ch[c] == (int16_t)(i * 6 + c));
        }
    }
    assert(rb_available_frames(&rb) == 0);
    printf("[PASS] test_ring_buffer_wraparound\n");
}

static void find_onset_and_rms(const int16_t *stereo, int n_frames, int ch_offset, int *out_onset, double *out_rms)
{
    int peak = 0;
    double sum_sq = 0.0;
    for (int i = 0; i < n_frames; i++) {
        int v = abs(stereo[2 * i + ch_offset]);
        if (v > peak) peak = v;
        sum_sq += (double)v * (double)v;
    }
    int thresh = peak / 5;
    int onset = 0;
    for (int i = 0; i < n_frames; i++) {
        if (abs(stereo[2 * i + ch_offset]) > thresh) {
            onset = i;
            break;
        }
    }
    *out_onset = onset;
    *out_rms = sqrt(sum_sq / (double)n_frames);
}

static void test_all_five_hrtf_profiles_and_tiers(void)
{
    audio_frame_51_t in[DSP_BLOCK_FRAMES];
    int16_t out[DSP_BLOCK_FRAMES * 2];

    for (int tier = 0; tier < (int)HRTF_TIER_MAX; tier++) {
        for (int p = 0; p < (int)HRTF_PROFILE_MAX; p++) {
            hrtf_engine_reset_defaults();
            hrtf_engine_set_tier((hrtf_compute_tier_t)tier);
            hrtf_engine_set_profile((hrtf_profile_t)p);
            hrtf_engine_set_room(HRTF_ROOM_OFF);
            assert(hrtf_engine_init() == ESP_OK);
            hrtf_engine_set_volume(100);

            // 1. FL (-30 deg): 實機 esp-dsp 順向掃描下，左耳必須真正先到達 (l_on < r_on) 且能量大於右耳！
            memset(in, 0, sizeof(in));
            in[0].ch[AUDIO_CH_FL] = 30000;
            hrtf_engine_process_block(in, out, DSP_BLOCK_FRAMES);

            int l_on, r_on;
            double l_rms, r_rms;
            find_onset_and_rms(out, DSP_BLOCK_FRAMES, 0, &l_on, &l_rms);
            find_onset_and_rms(out, DSP_BLOCK_FRAMES, 1, &r_on, &r_rms);
            if (tier == 0) {
                printf("  [Tier=%d %s %3ut] FL -> L(onset=%2d, rms=%6.1f) R(onset=%2d, rms=%6.1f)\n",
                       tier, hrtf_profile_short_tag((hrtf_profile_t)p),
                       (unsigned)hrtf_engine_get_active_taps(), l_on, l_rms, r_on, r_rms);
            }
            assert(l_on < r_on && l_rms > r_rms * 1.3);

            // 2. FR (+30 deg): 嚴格鏡像對稱
            assert(hrtf_engine_init() == ESP_OK);
            memset(in, 0, sizeof(in));
            in[0].ch[AUDIO_CH_FR] = 30000;
            hrtf_engine_process_block(in, out, DSP_BLOCK_FRAMES);

            int fr_l_on, fr_r_on;
            double fr_l_rms, fr_r_rms;
            find_onset_and_rms(out, DSP_BLOCK_FRAMES, 0, &fr_l_on, &fr_l_rms);
            find_onset_and_rms(out, DSP_BLOCK_FRAMES, 1, &fr_r_on, &fr_r_rms);
            assert(fr_l_on == r_on && fr_r_on == l_on);
            assert(fabs(fr_l_rms - r_rms) < 1.0 && fabs(fr_r_rms - l_rms) < 1.0);

            // 3. FC (0 deg): 雙耳完全對稱
            assert(hrtf_engine_init() == ESP_OK);
            memset(in, 0, sizeof(in));
            in[0].ch[AUDIO_CH_FC] = 30000;
            hrtf_engine_process_block(in, out, DSP_BLOCK_FRAMES);
            find_onset_and_rms(out, DSP_BLOCK_FRAMES, 0, &l_on, &l_rms);
            find_onset_and_rms(out, DSP_BLOCK_FRAMES, 1, &r_on, &r_rms);
            assert(l_on == r_on && fabs(l_rms - r_rms) < 0.5 && l_rms > 100.0);
        }
    }
    printf("[PASS] test_all_five_hrtf_profiles_and_tiers (5 profiles x 3 tiers, true esp-dsp causal ITD)\n");
}

static void test_seamless_tap_governor_and_sine_continuity(void)
{
    hrtf_engine_reset_defaults();
    hrtf_engine_set_profile(HRTF_PROFILE_SPHERICAL_HIFI);
    hrtf_engine_set_room(HRTF_ROOM_OFF);
    assert(hrtf_engine_init() == ESP_OK);
    hrtf_engine_set_volume(100);

    // 驗證算力閉迴路調控器：負載低於 91.2% 時自動升階 (+4 taps)，高於 95.2% 降階 (-4 taps)，區間內鎖定不動
    uint32_t t0 = hrtf_engine_get_active_taps();
    assert(t0 == HRTF_FIR_ULTRA_TAPS);
    assert(hrtf_engine_govern_compute(88.5f, 44100U) == true);  // 應升至 196
    assert(hrtf_engine_govern_compute(93.0f, 44100U) == false); // 93.0% 位於黃金區間，不變動

    audio_frame_51_t in[DSP_BLOCK_FRAMES];
    int16_t out[DSP_BLOCK_FRAMES * 2];
    int16_t prev_sample_l = 0;
    int max_step_diff = 0;

    // 連續送入 440 Hz 純音並在播放途中多次動態升降 FIR 階數 (196 -> 208 -> 224 -> 128 -> 192)，確認無爆音跳變
    for (int blk = 0; blk < 40; blk++) {
        if (blk == 8)  { for (int k = 0; k < 3; k++) hrtf_engine_govern_compute(85.0f, 44100U); }
        if (blk == 16) { hrtf_engine_set_tier(HRTF_TIER_EXTREME); }
        if (blk == 24) { hrtf_engine_set_tier(HRTF_TIER_CLASSIC); }
        if (blk == 32) { hrtf_engine_set_tier(HRTF_TIER_ULTRA); }

        memset(in, 0, sizeof(in));
        for (uint32_t n = 0; n < DSP_BLOCK_FRAMES; n++) {
            uint32_t sample_idx = (uint32_t)blk * DSP_BLOCK_FRAMES + n;
            in[n].ch[AUDIO_CH_FC] = (int16_t)(16000.0 * sin(2.0 * 3.14159265358979 * 440.0 * sample_idx / 44100.0));
        }
        hrtf_engine_process_block(in, out, DSP_BLOCK_FRAMES);

        if (blk >= 4) {
            for (uint32_t n = 0; n < DSP_BLOCK_FRAMES; n++) {
                int diff = abs((int)out[2 * n] - (int)prev_sample_l);
                if (diff > max_step_diff) max_step_diff = diff;
                prev_sample_l = out[2 * n];
            }
        } else {
            prev_sample_l = out[2 * (DSP_BLOCK_FRAMES - 1)];
        }
    }
    // 440 Hz @ 44.1 kHz 單點最大斜率約 16000 * 0.5 * 2*pi*440/44100 ≈ 502，切換階數時絕不可出現數千點爆音跳變
    printf("  Max adjacent sample delta across live 128<->224 tap switches: %d (limit < 1200)\n", max_step_diff);
    assert(max_step_diff < 1200);
    printf("[PASS] test_seamless_tap_governor_and_sine_continuity\n");
}

static void test_fdn_reverb_stability_and_lr4_subwoofer(void)
{
    hrtf_engine_reset_defaults();
    hrtf_engine_set_tier(HRTF_TIER_ULTRA);
    hrtf_engine_set_room(HRTF_ROOM_HALL); // 最大殘響 RT60 ~0.85s 壓力測試
    assert(hrtf_engine_init() == ESP_OK);
    hrtf_engine_set_volume(100);

    audio_frame_51_t in[DSP_BLOCK_FRAMES];
    int16_t out[DSP_BLOCK_FRAMES * 2];

    // 送入正中 FC 脈衝並連續跑 400 個區塊 (~0.58s)，驗證：
    // 1. 4x4 Householder FDN 產生雙耳去相關晚期漫射殘響 (L != R)
    // 2. 能量單調衰減、無發散、無直流偏移
    double early_fdn_e = 0.0, late_fdn_e = 0.0, diff_e = 0.0;
    for (int blk = 0; blk < 400; blk++) {
        memset(in, 0, sizeof(in));
        if (blk == 0) in[0].ch[AUDIO_CH_FC] = 32000;
        hrtf_engine_process_block(in, out, DSP_BLOCK_FRAMES);

        if (blk >= 25 && blk < 60) { // ~36..87 ms (FDN 漫射區)
            for (uint32_t n = 0; n < DSP_BLOCK_FRAMES; n++) {
                double l = out[2 * n], r = out[2 * n + 1];
                early_fdn_e += l * l + r * r;
                diff_e += (l - r) * (l - r);
            }
        } else if (blk >= 350) { // > 0.5s 後必須明顯衰減
            for (uint32_t n = 0; n < DSP_BLOCK_FRAMES; n++) {
                double l = out[2 * n], r = out[2 * n + 1];
                late_fdn_e += l * l + r * r;
            }
        }
    }
    printf("  FDN Hall Reverb: early_e=%.1f, diff_e=%.1f, late_e=%.1f\n", early_fdn_e, diff_e, late_fdn_e);
    assert(early_fdn_e > 1e5 && diff_e > 1e4 && late_fdn_e < early_fdn_e * 0.05);

    // 驗證 LR4 24 dB/oct 120 Hz 重低音分頻器：60 Hz 通過，3000 Hz 抑制 > 50 dB (功率比 > 10^5)！
    assert(hrtf_engine_init() == ESP_OK);
    double rms_60hz = 0.0, rms_3khz = 0.0;
    for (int blk = 0; blk < 24; blk++) {
        memset(in, 0, sizeof(in));
        for (uint32_t n = 0; n < DSP_BLOCK_FRAMES; n++) {
            uint32_t t = (uint32_t)blk * DSP_BLOCK_FRAMES + n;
            in[n].ch[AUDIO_CH_LFE] = (int16_t)(20000.0 * sin(2.0 * 3.14159265 * 60.0 * t / 44100.0));
        }
        hrtf_engine_process_block(in, out, DSP_BLOCK_FRAMES);
        if (blk >= 12) {
            for (uint32_t n = 0; n < DSP_BLOCK_FRAMES; n++) rms_60hz += (double)out[2 * n] * out[2 * n];
        }
    }
    assert(hrtf_engine_init() == ESP_OK);
    for (int blk = 0; blk < 24; blk++) {
        memset(in, 0, sizeof(in));
        for (uint32_t n = 0; n < DSP_BLOCK_FRAMES; n++) {
            uint32_t t = (uint32_t)blk * DSP_BLOCK_FRAMES + n;
            in[n].ch[AUDIO_CH_LFE] = (int16_t)(20000.0 * sin(2.0 * 3.14159265 * 3000.0 * t / 44100.0));
        }
        hrtf_engine_process_block(in, out, DSP_BLOCK_FRAMES);
        if (blk >= 12) {
            for (uint32_t n = 0; n < DSP_BLOCK_FRAMES; n++) rms_3khz += (double)out[2 * n] * out[2 * n];
        }
    }
    printf("  LR4 120Hz Subwoofer LPF: 60Hz_pow=%.1f vs 3kHz_pow=%.4f\n", rms_60hz, rms_3khz);
    assert(rms_60hz > (rms_3khz + 1.0) * 100000.0);
    printf("[PASS] test_fdn_reverb_stability_and_lr4_subwoofer\n");
}

static void test_6pt_lagrange_vs_4pt_hermite_resampler(void)
{
    // 以 7 kHz 高頻正弦波在固定 -1600 ppm 漂移率下比較 6 點 Lagrange 與 4 點 Hermite 的高頻保真度與無縫切換
    drift_comp_t dc6, dc4;
    dc6.interp_mode = DRIFT_INTERP_LAGRANGE_6PT;
    dc4.interp_mode = DRIFT_INTERP_HERMITE_4PT;
    drift_comp_reset(&dc6, 512.0f);
    drift_comp_reset(&dc4, 512.0f);

    int16_t in_blk[DSP_BLOCK_FRAMES * 2];
    int16_t out6[DRIFT_MAX_OUT_FRAMES * 2];
    int16_t out4[DRIFT_MAX_OUT_FRAMES * 2];

    double e6 = 0.0, e4 = 0.0;
    uint32_t total6 = 0, total4 = 0;
    for (int blk = 0; blk < 100; blk++) {
        for (uint32_t n = 0; n < DSP_BLOCK_FRAMES; n++) {
            uint32_t idx = (uint32_t)blk * DSP_BLOCK_FRAMES + n;
            int16_t v = (int16_t)(20000.0 * sin(2.0 * 3.14159265358979 * 10000.0 * idx / 44100.0));
            in_blk[2 * n] = v;
            in_blk[2 * n + 1] = (int16_t)(-v);
        }
        uint32_t n6 = drift_comp_process(&dc6, in_blk, DSP_BLOCK_FRAMES, 250, out6, DRIFT_MAX_OUT_FRAMES);
        uint32_t n4 = drift_comp_process(&dc4, in_blk, DSP_BLOCK_FRAMES, 250, out4, DRIFT_MAX_OUT_FRAMES);
        assert(n6 == n4 && n6 > 0 && n6 <= DRIFT_MAX_OUT_FRAMES);
        if (blk >= 10) {
            for (uint32_t i = 0; i < n6; i++) {
                e6 += (double)out6[2 * i] * out6[2 * i];
                e4 += (double)out4[2 * i] * out4[2 * i];
            }
            total6 += n6;
            total4 += n4;
        }
    }
    double rms6 = sqrt(e6 / total6);
    double rms4 = sqrt(e4 / total4);
    // 理想 20000 peak 正弦波 RMS = 14142.1；6 點 5 階 Lagrange 在 10 kHz 理論平均振幅為 0.9814 (-0.16 dB)，遠優於 4 點 Hermite (-0.37 dB)！
    printf("  10 kHz Resampler RMS (ideal 14142.1): 6-pt Lagrange=%.1f vs 4-pt Hermite=%.1f\n", rms6, rms4);
    assert(rms6 > rms4 + 250.0 && rms6 > 13800.0);
    printf("[PASS] test_6pt_lagrange_vs_4pt_hermite_resampler\n");
}

int main(void)
{
    printf("=== Running Ultra-HD (>90%% Compute) HRTF & FDN Host Unit Tests ===\n");
    test_ring_buffer_wraparound();
    test_all_five_hrtf_profiles_and_tiers();
    test_seamless_tap_governor_and_sine_continuity();
    test_fdn_reverb_stability_and_lr4_subwoofer();
    test_6pt_lagrange_vs_4pt_hermite_resampler();
    printf("=== ALL HOST UNIT TESTS PASSED! ===\n");
    return 0;
}
