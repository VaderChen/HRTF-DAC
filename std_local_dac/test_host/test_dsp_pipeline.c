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

static void test_all_three_hrtf_profiles(void)
{
    audio_frame_51_t in[DSP_BLOCK_FRAMES];
    int16_t out[DSP_BLOCK_FRAMES * 2];

    for (int p = 0; p < (int)HRTF_PROFILE_MAX; p++) {
        hrtf_engine_reset_defaults();
        hrtf_engine_set_profile((hrtf_profile_t)p);
        hrtf_engine_set_room(HRTF_ROOM_OFF);
        assert(hrtf_engine_init() == ESP_OK);
        hrtf_engine_set_volume(100);

        // 1. FL (-30 deg): 左耳先到且能量大於右耳
        memset(in, 0, sizeof(in));
        in[0].ch[AUDIO_CH_FL] = 30000;
        hrtf_engine_process_block(in, out, DSP_BLOCK_FRAMES);

        int l_on, r_on;
        double l_rms, r_rms;
        find_onset_and_rms(out, DSP_BLOCK_FRAMES, 0, &l_on, &l_rms);
        find_onset_and_rms(out, DSP_BLOCK_FRAMES, 1, &r_on, &r_rms);
        printf("  [%s] FL -> L(onset=%2d, rms=%.1f) R(onset=%2d, rms=%.1f)\n",
               hrtf_profile_short_tag((hrtf_profile_t)p), l_on, l_rms, r_on, r_rms);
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
    printf("[PASS] test_all_three_hrtf_profiles (KEMAR-DF+, Spherical Hi-Fi, KEMAR-Raw)\n");
}

static void test_room_externalizer_and_lfe_lpf(void)
{
    hrtf_engine_reset_defaults();
    hrtf_engine_set_room(HRTF_ROOM_CINEMA);
    assert(hrtf_engine_init() == ESP_OK);
    hrtf_engine_set_volume(100);

    audio_frame_51_t in[DSP_BLOCK_FRAMES];
    int16_t out[DSP_BLOCK_FRAMES * 2];

    // 送入一個 FL 脈衝後連續跑 16 個區塊 (1024 frames)，確認早期反射 (>320 samples) 有輸出且雙耳去相關
    double tail_energy_l = 0.0, tail_energy_r = 0.0, diff_energy = 0.0;
    for (int blk = 0; blk < 16; blk++) {
        memset(in, 0, sizeof(in));
        if (blk == 0) in[0].ch[AUDIO_CH_FL] = 30000;
        hrtf_engine_process_block(in, out, DSP_BLOCK_FRAMES);
        if (blk >= 5) { // sample >= 320 (7.25 ms 後的早期房間反射區段)
            for (uint32_t n = 0; n < DSP_BLOCK_FRAMES; n++) {
                double l = out[2 * n];
                double r = out[2 * n + 1];
                tail_energy_l += l * l;
                tail_energy_r += r * r;
                diff_energy   += (l - r) * (l - r);
            }
        }
    }
    assert(tail_energy_l > 1e4 && tail_energy_r > 1e4 && diff_energy > 1e3);

    // 驗證 LFE 120 Hz 低通濾波：60 Hz 正弦波正常通過，3000 Hz 高頻被大幅抑制 (> 25 dB)
    assert(hrtf_engine_init() == ESP_OK);
    double rms_60hz = 0.0, rms_3khz = 0.0;
    for (int blk = 0; blk < 20; blk++) {
        memset(in, 0, sizeof(in));
        for (uint32_t n = 0; n < DSP_BLOCK_FRAMES; n++) {
            uint32_t t = (uint32_t)blk * DSP_BLOCK_FRAMES + n;
            in[n].ch[AUDIO_CH_LFE] = (int16_t)(20000.0 * sin(2.0 * 3.14159265 * 60.0 * t / 44100.0));
        }
        hrtf_engine_process_block(in, out, DSP_BLOCK_FRAMES);
        if (blk >= 10) {
            for (uint32_t n = 0; n < DSP_BLOCK_FRAMES; n++) rms_60hz += (double)out[2 * n] * out[2 * n];
        }
    }
    assert(hrtf_engine_init() == ESP_OK);
    for (int blk = 0; blk < 20; blk++) {
        memset(in, 0, sizeof(in));
        for (uint32_t n = 0; n < DSP_BLOCK_FRAMES; n++) {
            uint32_t t = (uint32_t)blk * DSP_BLOCK_FRAMES + n;
            in[n].ch[AUDIO_CH_LFE] = (int16_t)(20000.0 * sin(2.0 * 3.14159265 * 3000.0 * t / 44100.0));
        }
        hrtf_engine_process_block(in, out, DSP_BLOCK_FRAMES);
        if (blk >= 10) {
            for (uint32_t n = 0; n < DSP_BLOCK_FRAMES; n++) rms_3khz += (double)out[2 * n] * out[2 * n];
        }
    }
    assert(rms_60hz > rms_3khz * 400.0); // > 26 dB 抑制比
    printf("[PASS] test_room_externalizer_and_lfe_lpf\n");
}

int main(void)
{
    printf("=== Running Upgraded HRTF Engine Host Unit Tests ===\n");
    test_ring_buffer_wraparound();
    test_all_three_hrtf_profiles();
    test_room_externalizer_and_lfe_lpf();
    printf("=== ALL TESTS PASSED! ===\n");
    return 0;
}
