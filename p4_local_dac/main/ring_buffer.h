#pragma once

#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include "app_config.h"

// SPSC 無鎖環形緩衝區：生產者 = USB ISR 或 AirPlay 播放任務 (都在 Core 0，同時只有一個)，消費者 = DSP 任務 (Core 1)
_Static_assert((RING_BUF_CAPACITY_FRAMES & (RING_BUF_CAPACITY_FRAMES - 1U)) == 0, "capacity must be a power of two");

typedef struct {
    int32_t frames[RING_BUF_CAPACITY_FRAMES][AUDIO_IN_CHANNELS];
    _Atomic uint32_t wr, rd;
    _Atomic uint32_t overruns;
} ring_t;

static inline uint32_t ring_level(const ring_t *r)
{
    return atomic_load_explicit(&r->wr, memory_order_acquire) - atomic_load_explicit(&r->rd, memory_order_relaxed);
}

static inline __attribute__((always_inline)) void ring_write(ring_t *r, const int32_t *src, uint32_t n)
{
    const uint32_t w = atomic_load_explicit(&r->wr, memory_order_relaxed);
    const uint32_t space = RING_BUF_CAPACITY_FRAMES - (w - atomic_load_explicit(&r->rd, memory_order_acquire));
    if (n > space) {
        atomic_fetch_add_explicit(&r->overruns, 1U, memory_order_relaxed);
        n = space;
    }
    for (uint32_t i = 0; i < n; i++) {
        int32_t *d = r->frames[(w + i) & (RING_BUF_CAPACITY_FRAMES - 1U)];
        for (uint32_t c = 0; c < AUDIO_IN_CHANNELS; c++) {
            d[c] = *src++;
        }
    }
    atomic_store_explicit(&r->wr, w + n, memory_order_release);
}

// 讀出最多 n 幀，不足部分補零；回傳實際幀數
static inline uint32_t ring_read(ring_t *r, int32_t dst[][AUDIO_IN_CHANNELS], uint32_t n)
{
    const uint32_t rd = atomic_load_explicit(&r->rd, memory_order_relaxed);
    const uint32_t avail = atomic_load_explicit(&r->wr, memory_order_acquire) - rd;
    const uint32_t m = (n < avail) ? n : avail;
    for (uint32_t i = 0; i < m; i++) {
        memcpy(dst[i], r->frames[(rd + i) & (RING_BUF_CAPACITY_FRAMES - 1U)], sizeof(dst[i]));
    }
    if (m < n) {
        memset(dst[m], 0, (n - m) * sizeof(dst[0]));
    }
    atomic_store_explicit(&r->rd, rd + m, memory_order_release);
    return m;
}

// 僅消費者可呼叫：丟棄全部積存資料
static inline void ring_flush(ring_t *r)
{
    atomic_store_explicit(&r->rd, atomic_load_explicit(&r->wr, memory_order_acquire), memory_order_release);
}
