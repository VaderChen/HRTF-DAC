#include "pcm_store.h"

#include <string.h>

void pcm_store_init(pcm_store_t *s, int32_t (*mem)[2], uint32_t cap)
{
    s->f = mem;
    s->cap = cap;
    s->mask = cap - 1U;
    s->base = s->end = 0;
    s->empty = true;
    memset(mem, 0, cap * sizeof(mem[0]));
}

// 只清寫過的部分：end 之後的格子本來就是空的，不必動到整塊 PSRAM
static void clear(pcm_store_t *s, uint32_t from, uint32_t n)
{
    const int32_t used = (int32_t)(s->end - from);
    n = used <= 0 ? 0U : (n < (uint32_t)used ? n : (uint32_t)used);
    while (n > 0U) {
        const uint32_t i = from & s->mask, m = (n < s->cap - i) ? n : s->cap - i;
        memset(s->f[i], 0, m * sizeof(s->f[0]));
        from += m;
        n -= m;
    }
}

void pcm_store_reset(pcm_store_t *s)
{
    if (!s->empty) {
        clear(s, s->base, s->cap);
    }
    s->empty = true;
}

void pcm_store_set_base(pcm_store_t *s, uint32_t base)
{
    if (s->empty) {
        return;
    }
    const int32_t d = (int32_t)(base - s->base);
    const uint32_t n = d < 0 ? 0U - (uint32_t)d : (uint32_t)d;
    if (n >= s->cap) {
        pcm_store_reset(s);
        return;
    }
    clear(s, d < 0 ? base + s->cap : s->base, n);       // 往前：清掉過期的；往回：清掉超出新視窗尾端的
    s->base = base;
    if ((int32_t)(s->end - base) < 0) {
        s->end = base;
    } else if (s->end - base > s->cap) {
        s->end = base + s->cap;
    }
}

uint32_t pcm_store_write(pcm_store_t *s, uint32_t rtp, const uint8_t *src, uint32_t frames, uint32_t bytes, uint32_t ch)
{
    if (s->empty) {
        s->empty = false;
        s->base = s->end = rtp;
    }
    uint32_t done = 0;
    for (uint32_t i = 0; i < frames; i++, src += bytes * ch) {
        const uint32_t t = rtp + i;
        if (t - s->base >= s->cap) {
            continue;
        }
        int32_t v[2];
        for (uint32_t c = 0; c < 2U; c++) {
            const uint8_t *p = src + (c < ch ? c * bytes : 0U);
            v[c] = (int32_t)(bytes == 3U ? ((uint32_t)p[0] << 8) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 24)
                                         : ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 24));
        }
        int32_t *d = s->f[t & s->mask];
        d[0] = v[0] | 1;
        d[1] = v[1];
        if ((int32_t)(t + 1U - s->end) > 0) {
            s->end = t + 1U;
        }
        done++;
    }
    return done;
}
