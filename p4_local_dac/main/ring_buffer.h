#pragma once

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "app_config.h"

// SPSC 無鎖環形緩衝區：生產者 = USB ISR 或 AirPlay 播放任務 (都在 Core 0，同時只有一個)，消費者 = DSP 任務 (Core 1)
// 每幀的聲道數可變：立體聲直通為 2，其餘為 AUDIO_IN_CHANNELS。同一塊記憶體，立體聲可放較多幀，供 384 kHz 使用
typedef struct {
    int32_t words[RING_BUF_WORDS];
    _Atomic uint32_t width;         // 每幀聲道數；0 = 更換格式中，丟棄寫入的資料
    _Atomic uint32_t cap;           // 可容納的幀數
    _Atomic uint32_t wr, rd;        // 0 ~ 2 cap - 1：容量不必是 2 的冪次，也能分辨全滿與全空
    _Atomic bool     writing;
    _Atomic uint32_t overruns;
} ring_t;

static inline uint32_t ring_used(uint32_t wr, uint32_t rd, uint32_t cap) { return wr >= rd ? wr - rd : wr + 2U * cap - rd; }

static inline uint32_t ring_advance(uint32_t pos, uint32_t n, uint32_t cap)
{
    pos += n;
    return pos >= 2U * cap ? pos - 2U * cap : pos;
}

static inline uint32_t ring_level(const ring_t *r)
{
    const uint32_t wr = atomic_load_explicit(&r->wr, memory_order_acquire);
    return ring_used(wr, atomic_load_explicit(&r->rd, memory_order_relaxed), atomic_load_explicit(&r->cap, memory_order_relaxed));
}

// 32-bit 逐字複製：生產者在 ISR 內執行，不呼叫可能位於 Flash 的函式
static inline __attribute__((always_inline)) void ring_copy(int32_t *restrict d, const int32_t *restrict s, uint32_t words)
{
    for (uint32_t i = 0; i < words; i++) {
        d[i] = s[i];
    }
}

static inline __attribute__((always_inline)) void ring_write(ring_t *r, const int32_t *src, uint32_t width, uint32_t n)
{
    atomic_store(&r->writing, true);                        // 之後才讀 width：消費者改格式時會等待寫入結束
    if (atomic_load(&r->width) == width) {
        const uint32_t cap = atomic_load_explicit(&r->cap, memory_order_relaxed);
        const uint32_t w = atomic_load_explicit(&r->wr, memory_order_relaxed);
        const uint32_t space = cap - ring_used(w, atomic_load_explicit(&r->rd, memory_order_acquire), cap);
        if (n > space) {
            atomic_fetch_add_explicit(&r->overruns, 1U, memory_order_relaxed);
            n = space;
        }
        const uint32_t at = w >= cap ? w - cap : w, head = n < cap - at ? n : cap - at;
        ring_copy(&r->words[at * width], src, head * width);
        ring_copy(r->words, src + head * width, (n - head) * width);
        atomic_store_explicit(&r->wr, ring_advance(w, n, cap), memory_order_release);
    }
    atomic_store(&r->writing, false);
}

// 以下僅消費者可呼叫。讀出最多 n 幀，不足部分補零；回傳實際幀數
static inline uint32_t ring_read(ring_t *r, int32_t *dst, uint32_t n)
{
    const uint32_t width = atomic_load_explicit(&r->width, memory_order_relaxed), cap = atomic_load_explicit(&r->cap, memory_order_relaxed);
    const uint32_t rd = atomic_load_explicit(&r->rd, memory_order_relaxed);
    const uint32_t avail = ring_used(atomic_load_explicit(&r->wr, memory_order_acquire), rd, cap);
    const uint32_t m = (n < avail) ? n : avail;
    const uint32_t at = rd >= cap ? rd - cap : rd, head = m < cap - at ? m : cap - at;
    memcpy(dst, &r->words[at * width], head * width * sizeof(int32_t));
    memcpy(dst + head * width, r->words, (m - head) * width * sizeof(int32_t));
    memset(dst + m * width, 0, (n - m) * width * sizeof(int32_t));
    atomic_store_explicit(&r->rd, ring_advance(rd, m, cap), memory_order_release);
    return m;
}

// 丟棄全部積存資料
static inline void ring_flush(ring_t *r)
{
    atomic_store_explicit(&r->rd, atomic_load_explicit(&r->wr, memory_order_acquire), memory_order_release);
}

// 改變每幀聲道數。先呼叫 ring_close()，等 ring_closed() 為真 (寫入中的資料已結束) 再呼叫 ring_open()
static inline void ring_close(ring_t *r)        { atomic_store(&r->width, 0U); }
static inline bool ring_closed(const ring_t *r) { return !atomic_load(&r->writing); }
static inline void ring_open(ring_t *r, uint32_t width)
{
    atomic_store(&r->cap, RING_BUF_WORDS / width);
    atomic_store(&r->wr, 0U);
    atomic_store(&r->rd, 0U);
    atomic_store(&r->width, width);
}
