#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <assert.h>

#include "app_config.h"
#include "ring_buffer.h"
#include "hrtf_engine.h"

static void test_ring_buffer_wraparound(void)
{
    lockfree_ringbuf_t rb;
    rb_init(&rb);

    audio_frame_51_t wbuf[1500];
    audio_frame_51_t rbuf[1500];

    // 第一輪寫入 1500 幀並讀出 1000 幀，製造非零起始偏移
    for (int i = 0; i < 1500; i++) {
        for (int c = 0; c < 6; c++) {
            wbuf[i].ch[c] = (int16_t)(i * 6 + c);
        }
    }
    assert(rb_write_frames(&rb, wbuf, 1500) == 1500);
    assert(rb_available_frames(&rb) == 1500);
    assert(rb_read_frames(&rb, rbuf, 1000) == 1000);
    for (int i = 0; i < 1000; i++) {
        for (int c = 0; c < 6; c++) {
            assert(rbuf[i].ch[c] == (int16_t)(i * 6 + c));
        }
    }

    // 第二輪再寫入 1200 幀 (跨過 2048 邊界 wrap-around)
    assert(rb_write_frames(&rb, wbuf, 1200) == 1200);
    assert(rb_available_frames(&rb) == 1700);

    // 讀出第一輪剩餘 500 幀
    assert(rb_read_frames(&rb, rbuf, 500) == 500);
    for (int i = 0; i < 500; i++) {
        for (int c = 0; c < 6; c++) {
            assert(rbuf[i].ch[c] == (int16_t)((1000 + i) * 6 + c));
        }
    }

    // 讀出第二輪 1200 幀 (驗證跨邊界 bit-exact)
    assert(rb_read_frames(&rb, rbuf, 1200) == 1200);
    for (int i = 0; i < 1200; i++) {
        for (int c = 0; c < 6; c++) {
            assert(rbuf[i].ch[c] == (int16_t)(i * 6 + c));
        }
    }
    assert(rb_available_frames(&rb) == 0);
    printf("[PASS] test_ring_buffer_wraparound (bit-exact across 2048-frame boundary)\n");
}

static void find_peak(const int16_t *stereo, int n_frames, int ch_offset, int *out_idx, int *out_val)
{
    int best_i = -1, best_v = 0;
    for (int i = 0; i < n_frames; i++) {
        int v = abs(stereo[2 * i + ch_offset]);
        if (v > best_v) {
            best_v = v;
            best_i = i;
        }
    }
    *out_idx = best_i;
    *out_val = best_v;
}

static void test_hrtf_spatial_itd_ild(void)
{
    assert(hrtf_engine_init() == ESP_OK);
    hrtf_engine_set_bypass(false);
    hrtf_engine_set_mute(false);
    hrtf_engine_set_volume(100);

    audio_frame_51_t in[DSP_BLOCK_FRAMES];
    int16_t out[DSP_BLOCK_FRAMES * 2];

    // 1. 測試 FL (-30 deg): 左耳應比右耳早到達 (ITD) 且音量較大 (ILD)
    memset(in, 0, sizeof(in));
    in[0].ch[AUDIO_CH_FL] = 30000;
    hrtf_engine_process_block(in, out, DSP_BLOCK_FRAMES);

    int l_idx, l_val, r_idx, r_val;
    find_peak(out, DSP_BLOCK_FRAMES, 0, &l_idx, &l_val);
    find_peak(out, DSP_BLOCK_FRAMES, 1, &r_idx, &r_val);
    printf("  FL impulse -> L(tap=%d, amp=%d), R(tap=%d, amp=%d)\n", l_idx, l_val, r_idx, r_val);
    assert(l_idx < r_idx && l_val > r_val);

    // 清空 FIR 延遲線
    assert(hrtf_engine_init() == ESP_OK);

    // 2. 測試 FR (+30 deg): 應與 FL 完全鏡像對稱
    memset(in, 0, sizeof(in));
    in[0].ch[AUDIO_CH_FR] = 30000;
    hrtf_engine_process_block(in, out, DSP_BLOCK_FRAMES);

    int fr_l_idx, fr_l_val, fr_r_idx, fr_r_val;
    find_peak(out, DSP_BLOCK_FRAMES, 0, &fr_l_idx, &fr_l_val);
    find_peak(out, DSP_BLOCK_FRAMES, 1, &fr_r_idx, &fr_r_val);
    printf("  FR impulse -> L(tap=%d, amp=%d), R(tap=%d, amp=%d)\n", fr_l_idx, fr_l_val, fr_r_idx, fr_r_val);
    assert(fr_l_idx == r_idx && fr_r_idx == l_idx && fr_l_val == r_val && fr_r_val == l_val);

    // 3. 測試 FC (0 deg): 雙耳到達時間與音量完全一致
    assert(hrtf_engine_init() == ESP_OK);
    memset(in, 0, sizeof(in));
    in[0].ch[AUDIO_CH_FC] = 30000;
    hrtf_engine_process_block(in, out, DSP_BLOCK_FRAMES);
    find_peak(out, DSP_BLOCK_FRAMES, 0, &l_idx, &l_val);
    find_peak(out, DSP_BLOCK_FRAMES, 1, &r_idx, &r_val);
    printf("  FC impulse -> L(tap=%d, amp=%d), R(tap=%d, amp=%d)\n", l_idx, l_val, r_idx, r_val);
    assert(l_idx == r_idx && l_val == r_val && l_val > 0);

    // 4. 測試 LFE: 無延遲 (tap 0) 且雙耳均分
    assert(hrtf_engine_init() == ESP_OK);
    memset(in, 0, sizeof(in));
    in[0].ch[AUDIO_CH_LFE] = 30000;
    hrtf_engine_process_block(in, out, DSP_BLOCK_FRAMES);
    find_peak(out, DSP_BLOCK_FRAMES, 0, &l_idx, &l_val);
    find_peak(out, DSP_BLOCK_FRAMES, 1, &r_idx, &r_val);
    printf("  LFE impulse-> L(tap=%d, amp=%d), R(tap=%d, amp=%d)\n", l_idx, l_val, r_idx, r_val);
    assert(l_idx == 0 && r_idx == 0 && l_val == r_val && l_val > 0);

    printf("[PASS] test_hrtf_spatial_itd_ild (FL/FR mirror, FC centered, LFE zero-delay)\n");
}

static void test_saturation_and_controls(void)
{
    assert(hrtf_engine_init() == ESP_OK);
    hrtf_engine_set_bypass(true); // Bypass 6 聲道同時滿幅，測試極端過載飽和保護

    audio_frame_51_t in[DSP_BLOCK_FRAMES];
    int16_t out[DSP_BLOCK_FRAMES * 2];

    for (uint32_t i = 0; i < DSP_BLOCK_FRAMES; i++) {
        for (int c = 0; c < 6; c++) {
            in[i].ch[c] = (i % 2 == 0) ? 32767 : -32768;
        }
    }
    hrtf_engine_process_block(in, out, DSP_BLOCK_FRAMES);

    // 確認正輸入絕不繞回成負值、負輸入絕不繞回成正值
    for (uint32_t i = 0; i < DSP_BLOCK_FRAMES; i++) {
        if (i % 2 == 0) {
            assert(out[2 * i] > 28000 && out[2 * i + 1] > 28000);
        } else {
            assert(out[2 * i] < -28000 && out[2 * i + 1] < -28000);
        }
    }

    // 驗證 6 聲道峰值偵測
    float peaks[AUDIO_IN_CHANNELS];
    hrtf_engine_get_and_reset_peaks(peaks);
    for (int c = 0; c < 6; c++) {
        assert(peaks[c] > 0.99f);
    }

    // 驗證靜音控制
    hrtf_engine_set_mute(true);
    hrtf_engine_process_block(in, out, DSP_BLOCK_FRAMES);
    for (uint32_t i = 0; i < DSP_BLOCK_FRAMES * 2; i++) {
        assert(out[i] == 0);
    }

    printf("[PASS] test_saturation_and_controls (no wrap-around clipping, peak meter & mute OK)\n");
}

int main(void)
{
    printf("=== Running std_local_dac Host DSP & RingBuffer Unit Tests ===\n");
    test_ring_buffer_wraparound();
    test_hrtf_spatial_itd_ild();
    test_saturation_and_controls();
    printf("=== ALL TESTS PASSED! ===\n");
    return 0;
}
