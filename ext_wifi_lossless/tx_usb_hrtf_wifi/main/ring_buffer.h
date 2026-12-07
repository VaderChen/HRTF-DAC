#pragma once

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdatomic.h>
#include "app_config.h"

#ifdef __cplusplus
extern "C" {
#endif

// 編譯期檢查：緩衝區容量必須為 2 的冪次，才能使用 & (CAP - 1) 取代取餘數
_Static_assert((RING_BUF_CAPACITY_FRAMES & (RING_BUF_CAPACITY_FRAMES - 1)) == 0,
               "RING_BUF_CAPACITY_FRAMES must be a power of two");

// 單一 5.1 音訊幀 (6 聲道交錯 int16_t = 12 bytes)
typedef struct __attribute__((packed)) {
    int16_t ch[AUDIO_IN_CHANNELS];
} audio_frame_51_t;

// =============================================================================
// 單生產者 / 單消費者 (SPSC) 無鎖環形緩衝區
// - Producer (Core 0 USB UAC2 callback) 僅更新 write_idx
// - Consumer (Core 1 HRTF DSP task)     僅更新 read_idx
// - 使用 C11 atomic acquire/release 確保雙核心記憶體可見性，完全無需 Mutex/Spinlock
// =============================================================================
typedef struct {
    audio_frame_51_t frames[RING_BUF_CAPACITY_FRAMES];
    _Atomic uint32_t write_idx;
    _Atomic uint32_t read_idx;
    _Atomic uint32_t overrun_count;   // 緩衝區滿載溢位統計
    _Atomic uint32_t underrun_count;  // 緩衝區欠載統計
} lockfree_ringbuf_t;

static inline void rb_init(lockfree_ringbuf_t *rb)
{
    memset(rb->frames, 0, sizeof(rb->frames));
    atomic_store_explicit(&rb->write_idx, 0, memory_order_relaxed);
    atomic_store_explicit(&rb->read_idx, 0, memory_order_relaxed);
    atomic_store_explicit(&rb->overrun_count, 0, memory_order_relaxed);
    atomic_store_explicit(&rb->underrun_count, 0, memory_order_relaxed);
}

static inline uint32_t rb_available_frames(const lockfree_ringbuf_t *rb)
{
    uint32_t w = atomic_load_explicit(&rb->write_idx, memory_order_acquire);
    uint32_t r = atomic_load_explicit(&rb->read_idx, memory_order_relaxed);
    return (uint32_t)(w - r);
}

static inline uint32_t rb_free_frames(const lockfree_ringbuf_t *rb)
{
    return RING_BUF_CAPACITY_FRAMES - rb_available_frames(rb);
}

// Core 0 呼叫：寫入 n_frames 筆 5.1 音訊幀（非阻塞，若空間不足則寫入可容納部分並記錄 overrun）
static inline uint32_t rb_write_frames(lockfree_ringbuf_t *rb,
                                       const audio_frame_51_t *src,
                                       uint32_t n_frames)
{
    const uint32_t mask = RING_BUF_CAPACITY_FRAMES - 1U;
    uint32_t w = atomic_load_explicit(&rb->write_idx, memory_order_relaxed);
    uint32_t r = atomic_load_explicit(&rb->read_idx, memory_order_acquire);

    uint32_t free_space = RING_BUF_CAPACITY_FRAMES - (uint32_t)(w - r);
    if (n_frames > free_space) {
        atomic_fetch_add_explicit(&rb->overrun_count, 1, memory_order_relaxed);
        n_frames = free_space;
    }
    if (n_frames == 0) {
        return 0;
    }

    uint32_t pos = w & mask;
    uint32_t first_chunk = RING_BUF_CAPACITY_FRAMES - pos;
    if (first_chunk > n_frames) {
        first_chunk = n_frames;
    }

    memcpy(&rb->frames[pos], src, first_chunk * sizeof(audio_frame_51_t));
    uint32_t second_chunk = n_frames - first_chunk;
    if (second_chunk > 0) {
        memcpy(&rb->frames[0], src + first_chunk, second_chunk * sizeof(audio_frame_51_t));
    }

    atomic_store_explicit(&rb->write_idx, w + n_frames, memory_order_release);
    return n_frames;
}

// Core 1 呼叫：讀取 n_frames 筆 5.1 音訊幀（若資料不足則回傳實際讀取數並記錄 underrun）
static inline uint32_t rb_read_frames(lockfree_ringbuf_t *rb,
                                      audio_frame_51_t *dst,
                                      uint32_t n_frames)
{
    const uint32_t mask = RING_BUF_CAPACITY_FRAMES - 1U;
    uint32_t r = atomic_load_explicit(&rb->read_idx, memory_order_relaxed);
    uint32_t w = atomic_load_explicit(&rb->write_idx, memory_order_acquire);

    uint32_t avail = (uint32_t)(w - r);
    if (n_frames > avail) {
        atomic_fetch_add_explicit(&rb->underrun_count, 1, memory_order_relaxed);
        n_frames = avail;
    }
    if (n_frames == 0) {
        return 0;
    }

    uint32_t pos = r & mask;
    uint32_t first_chunk = RING_BUF_CAPACITY_FRAMES - pos;
    if (first_chunk > n_frames) {
        first_chunk = n_frames;
    }

    memcpy(dst, &rb->frames[pos], first_chunk * sizeof(audio_frame_51_t));
    uint32_t second_chunk = n_frames - first_chunk;
    if (second_chunk > 0) {
        memcpy(dst + first_chunk, &rb->frames[0], second_chunk * sizeof(audio_frame_51_t));
    }

    atomic_store_explicit(&rb->read_idx, r + n_frames, memory_order_release);
    return n_frames;
}

#ifdef __cplusplus
}
#endif
