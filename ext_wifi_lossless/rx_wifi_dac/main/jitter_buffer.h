#pragma once

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdatomic.h>
#include "app_config.h"

#ifdef __cplusplus
extern "C" {
#endif

_Static_assert((JB_CAPACITY_FRAMES & (JB_CAPACITY_FRAMES - 1)) == 0,
               "JB_CAPACITY_FRAMES must be a power of two");

typedef struct __attribute__((packed)) {
    int16_t l;
    int16_t r;
} stereo_frame_t;

// =============================================================================
// 單生產者 / 單消費者 (SPSC) 無鎖立體聲 Jitter Buffer
//   Core 0 (UDP RX) 寫入 -> Core 1 (ASRC + I2S) 讀取
// =============================================================================
typedef struct {
    stereo_frame_t frames[JB_CAPACITY_FRAMES];
    _Atomic uint32_t write_idx;
    _Atomic uint32_t read_idx;
    _Atomic uint32_t overrun_count;
    _Atomic uint32_t underrun_count;
} jitter_buffer_t;

static inline void jb_init(jitter_buffer_t *jb)
{
    memset(jb->frames, 0, sizeof(jb->frames));
    atomic_store_explicit(&jb->write_idx, 0, memory_order_relaxed);
    atomic_store_explicit(&jb->read_idx, 0, memory_order_relaxed);
    atomic_store_explicit(&jb->overrun_count, 0, memory_order_relaxed);
    atomic_store_explicit(&jb->underrun_count, 0, memory_order_relaxed);
}

static inline uint32_t jb_available_frames(const jitter_buffer_t *jb)
{
    uint32_t w = atomic_load_explicit(&jb->write_idx, memory_order_acquire);
    uint32_t r = atomic_load_explicit(&jb->read_idx, memory_order_relaxed);
    return (uint32_t)(w - r);
}

static inline uint32_t jb_write_frames(jitter_buffer_t *jb,
                                       const stereo_frame_t *src,
                                       uint32_t n_frames)
{
    const uint32_t mask = JB_CAPACITY_FRAMES - 1U;
    uint32_t w = atomic_load_explicit(&jb->write_idx, memory_order_relaxed);
    uint32_t r = atomic_load_explicit(&jb->read_idx, memory_order_acquire);

    uint32_t free_space = JB_CAPACITY_FRAMES - (uint32_t)(w - r);
    if (n_frames > free_space) {
        atomic_fetch_add_explicit(&jb->overrun_count, 1, memory_order_relaxed);
        n_frames = free_space;
    }
    if (n_frames == 0) {
        return 0;
    }

    uint32_t pos = w & mask;
    uint32_t first = JB_CAPACITY_FRAMES - pos;
    if (first > n_frames) {
        first = n_frames;
    }
    memcpy(&jb->frames[pos], src, first * sizeof(stereo_frame_t));
    uint32_t second = n_frames - first;
    if (second > 0) {
        memcpy(&jb->frames[0], src + first, second * sizeof(stereo_frame_t));
    }

    atomic_store_explicit(&jb->write_idx, w + n_frames, memory_order_release);
    return n_frames;
}

static inline bool jb_pop_one(jitter_buffer_t *jb, stereo_frame_t *out)
{
    uint32_t r = atomic_load_explicit(&jb->read_idx, memory_order_relaxed);
    uint32_t w = atomic_load_explicit(&jb->write_idx, memory_order_acquire);
    if (w == r) {
        return false;
    }
    *out = jb->frames[r & (JB_CAPACITY_FRAMES - 1U)];
    atomic_store_explicit(&jb->read_idx, r + 1U, memory_order_release);
    return true;
}

#ifdef __cplusplus
}
#endif
