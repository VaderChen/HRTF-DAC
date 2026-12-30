#pragma once

#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

// 單一寫入者、單一讀取者的位元組緩衝區：TCP 收到的壓縮封包 (容量為 2 的冪次)
typedef struct {
    uint8_t *mem;
    uint32_t cap;
    _Atomic uint32_t wr, rd;
} byte_fifo_t;

static inline uint32_t byte_fifo_level(const byte_fifo_t *f)
{
    return atomic_load_explicit(&f->wr, memory_order_acquire) - atomic_load_explicit(&f->rd, memory_order_acquire);
}

// 可直接寫入的連續空間
static inline uint8_t *byte_fifo_space(const byte_fifo_t *f, uint32_t *n)
{
    const uint32_t w = atomic_load_explicit(&f->wr, memory_order_relaxed) & (f->cap - 1U);
    const uint32_t space = f->cap - byte_fifo_level(f);
    *n = space < f->cap - w ? space : f->cap - w;
    return f->mem + w;
}

static inline void byte_fifo_commit(byte_fifo_t *f, uint32_t n) { atomic_fetch_add_explicit(&f->wr, n, memory_order_release); }
static inline void byte_fifo_skip(byte_fifo_t *f, uint32_t n)   { atomic_fetch_add_explicit(&f->rd, n, memory_order_release); }

// 複製但不取出；呼叫端需先確認資料量足夠
static inline void byte_fifo_peek(const byte_fifo_t *f, uint32_t skip, uint8_t *dst, uint32_t n)
{
    const uint32_t r = (atomic_load_explicit(&f->rd, memory_order_relaxed) + skip) & (f->cap - 1U);
    const uint32_t a = n < f->cap - r ? n : f->cap - r;
    memcpy(dst, f->mem + r, a);
    memcpy(dst + a, f->mem, n - a);
}

// 僅在寫入者與讀取者都停止時呼叫
static inline void byte_fifo_reset(byte_fifo_t *f)
{
    atomic_store(&f->wr, 0U);
    atomic_store(&f->rd, 0U);
}
