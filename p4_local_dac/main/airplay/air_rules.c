#include "air_rules.h"

#include <string.h>

// --- 清除 ---

#define SEQ_MASK 0x7FFFFFU          // 序號 23 位元

static int32_t seq_diff(uint32_t a, uint32_t b)
{
    return (int32_t)((a - b) << 9) >> 9;
}

void air_flush_reset(air_flush_t *f) { memset(f, 0, sizeof(*f)); }

void air_flush_now(air_flush_t *f, uint32_t until_seq)
{
    air_flush_reset(f);
    f->now = until_seq != 0U;
    f->now_until = until_seq & SEQ_MASK;
}

bool air_flush_later(air_flush_t *f, uint32_t from_seq, uint32_t until_seq)
{
    if (f->count >= AIR_FLUSH_MAX) {
        return false;
    }
    f->later[f->count].from = from_seq & SEQ_MASK;
    f->later[f->count++].until = until_seq & SEQ_MASK;
    return true;
}

bool air_flush_drops(air_flush_t *f, uint32_t seq)
{
    if (f->now) {
        if (seq_diff(seq, f->now_until) < 0) {
            return true;
        }
        air_flush_reset(f);
        return false;
    }
    for (uint32_t i = 0; i < f->count; i++) {
        if (f->later[i].from == seq) {
            f->ranged = true;
            f->ranged_until = f->later[i].until;
            f->later[i] = f->later[--f->count];
            break;
        }
    }
    if (f->ranged && seq_diff(seq, f->ranged_until) >= 0) {
        f->ranged = false;
    }
    return f->ranged;
}

// --- 遺失補送 ---

#define RTX_FIRST_MS 100U           // Wi-Fi 封包可能只是順序對調，先等一下
#define RTX_RETRY_MS 250U
#define RTX_COUNT_MAX 64U

void air_rtx_reset(air_rtx_t *r) { memset(r, 0, sizeof(*r)); }

void air_rtx_received(air_rtx_t *r, uint16_t seq, uint32_t now_ms)
{
    const int32_t d = (int16_t)(seq - r->newest);
    if (!r->started || d >= (int32_t)AIR_RTX_WINDOW || d <= -(int32_t)AIR_RTX_WINDOW) {     // 新串流或中斷太久：重新開始
        memset(r->slot, 0, sizeof(r->slot));
        r->started = true;
        r->newest = seq;
        return;
    }
    if (d <= 0) {
        if (r->slot[seq % AIR_RTX_WINDOW].missing) {
            r->slot[seq % AIR_RTX_WINDOW].missing = false;
            r->recovered++;
        }
        return;
    }
    for (uint16_t s = (uint16_t)(r->newest + 1U); s != seq; s++) {
        r->slot[s % AIR_RTX_WINDOW].missing = true;
        r->slot[s % AIR_RTX_WINDOW].since_ms = now_ms;
        r->slot[s % AIR_RTX_WINDOW].asked = 0;
        r->lost++;
    }
    r->slot[seq % AIR_RTX_WINDOW].missing = false;
    r->newest = seq;
}

uint32_t air_rtx_due(air_rtx_t *r, uint16_t oldest, uint32_t now_ms, uint16_t *first)
{
    if (!r->started) {
        return 0;
    }
    uint32_t n = 0;
    for (uint32_t back = AIR_RTX_WINDOW - 1U; back > 0U; back--) {
        const uint16_t s = (uint16_t)(r->newest - back);
        const uint32_t i = s % AIR_RTX_WINDOW;
        if (r->slot[i].missing && (int16_t)(s - oldest) < 0) {
            r->slot[i].missing = false;
        }
        const bool due = r->slot[i].missing && (r->slot[i].asked ? now_ms - r->slot[i].asked_ms >= RTX_RETRY_MS
                                                                 : now_ms - r->slot[i].since_ms >= RTX_FIRST_MS);
        if (!due) {
            if (n > 0U) {
                break;
            }
            continue;
        }
        if (n == 0U) {
            *first = s;
        }
        r->slot[i].asked = 1;
        r->slot[i].asked_ms = now_ms;
        if (++n == RTX_COUNT_MAX) {
            break;
        }
    }
    r->requested += n;
    return n;
}

void air_rtx_request(uint8_t out[8], uint16_t request_seq, uint16_t first, uint16_t count)
{
    out[0] = 0x80;
    out[1] = 0x80 | 85;
    out[2] = (uint8_t)(request_seq >> 8);
    out[3] = (uint8_t)request_seq;
    out[4] = (uint8_t)(first >> 8);
    out[5] = (uint8_t)first;
    out[6] = (uint8_t)(count >> 8);
    out[7] = (uint8_t)count;
}

// --- 時間對齊 ---

bool air_target_rtp(const air_anchor_t *a, int64_t now_ns, uint32_t rate, uint32_t latency, uint32_t *rtp)
{
    const int64_t day = 86400LL * 1000000000LL;
    if (!a->valid) {
        return false;
    }
    const int64_t dt = (int64_t)((uint64_t)now_ns - (uint64_t)a->apple_ns);
    if (dt > day || dt < -day) {
        return false;
    }
    int64_t n = dt / 1000000000LL * rate;                   // 分兩段計算，乘積不會溢位
    n += dt % 1000000000LL * (int64_t)rate / 1000000000LL;
    *rtp = a->rtp + (uint32_t)n - latency;
    return true;
}

// --- 封包解析 ---

uint32_t air_be16(const uint8_t *p) { return ((uint32_t)p[0] << 8) | p[1]; }
uint32_t air_be32(const uint8_t *p) { return (air_be16(p) << 16) | air_be16(p + 2); }
uint64_t air_be64(const uint8_t *p) { return ((uint64_t)air_be32(p) << 32) | air_be32(p + 4); }

air_header_t air_parse_header(const uint8_t *p)
{
    return (air_header_t){ .seq = air_be32(p) & SEQ_MASK, .rtp = air_be32(p + 4), .ssrc = air_be32(p + 8) };
}

uint32_t air_rtp_payload(const uint8_t *p, uint32_t len)
{
    if (len < 12U || (p[0] >> 6) != 2U || (p[1] & 0x7FU) != 96U) {
        return 0;
    }
    uint32_t off = 12U + (p[0] & 0x0FU) * 4U;
    if (p[0] & 0x10U) {
        if (off + 4U > len) {
            return 0;
        }
        off += 4U + air_be16(p + off + 2U) * 4U;
    }
    return off < len ? off : 0U;
}

bool air_parse_anchor(const uint8_t *p, uint32_t len, air_anchor_t *a)
{
    if (len < 28U || (p[1] & 0x7FU) != 87U) {
        return false;
    }
    a->rtp = air_be32(p + 4);
    a->apple_ns = (int64_t)air_be64(p + 8);
    a->clock_id = air_be64(p + 20);
    a->valid = a->apple_ns > 0 && a->clock_id != 0U;
    return a->valid;
}

bool air_format_from_ssrc(uint32_t ssrc, air_format_t *f)
{
    switch (ssrc) {
        case 0x0000FACEU: *f = (air_format_t){ AIR_CODEC_ALAC, 44100, 16, 352 };  return true;
        case 0x15000000U: *f = (air_format_t){ AIR_CODEC_ALAC, 48000, 24, 352 };  return true;
        case 0x16000000U: *f = (air_format_t){ AIR_CODEC_AAC,  44100, 16, 1024 }; return true;
        case 0x17000000U: *f = (air_format_t){ AIR_CODEC_AAC,  48000, 16, 1024 }; return true;
        default: return false;
    }
}

void air_alac_cookie(uint8_t out[24], const air_format_t *f)
{
    memset(out, 0, 24);
    out[2] = (uint8_t)(f->frames >> 8);
    out[3] = (uint8_t)f->frames;
    out[5] = (uint8_t)f->bits;
    out[6] = 40;                    // pb, mb, kb：ALAC 參考實作的預設值
    out[7] = 10;
    out[8] = 14;
    out[9] = 2;
    out[11] = 255;                  // maxRun
    out[21] = (uint8_t)(f->rate >> 16);
    out[22] = (uint8_t)(f->rate >> 8);
    out[23] = (uint8_t)f->rate;
}

void air_adts_header(uint8_t out[7], uint32_t rate, uint32_t payload_len)
{
    const uint32_t len = payload_len + 7U, sf = rate == 48000U ? 3U : 4U;
    out[0] = 0xFF;
    out[1] = 0xF1;                                      // MPEG-4，無 CRC
    out[2] = (uint8_t)((1U << 6) | (sf << 2));          // AAC-LC
    out[3] = (uint8_t)((2U << 6) | (len >> 11));        // 2 聲道
    out[4] = (uint8_t)(len >> 3);
    out[5] = (uint8_t)((len << 5) | 0x1FU);
    out[6] = 0xFC;
}
