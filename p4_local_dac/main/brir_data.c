#include "brir_data.h"

#include <string.h>

// 內嵌資料不保證 4-byte 對齊，一律以 memcpy 讀取
static uint32_t rd_u32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

#define BFP_BLOCK   16U
#define BFP_BYTES   41U
#define PACKED(n)   ((n) / BFP_BLOCK * BFP_BYTES)

static void unpack(const uint8_t *p, uint32_t n, float *out)
{
    for (uint32_t i = 0; i < n; i += BFP_BLOCK) {
        const uint32_t bits = (uint32_t)(127 + (int8_t)*p++ - 12) << 23;    // 尾數置於高 20 bit，故再除以 2^12
        float scale;
        memcpy(&scale, &bits, 4);
        for (uint32_t k = 0; k < BFP_BLOCK; k += 2U, p += 5) {
            const uint32_t a = (uint32_t)p[0] << 12 | (uint32_t)p[1] << 20 | (uint32_t)p[2] << 28;
            const uint32_t b = (uint32_t)(p[2] & 0xF0U) << 8 | (uint32_t)p[3] << 16 | (uint32_t)p[4] << 24;
            out[i + k]      = (float)(int32_t)a * scale;
            out[i + k + 1U] = (float)(int32_t)b * scale;
        }
    }
}

bool brir_data_open(brir_data_t *d, const uint8_t *blob, size_t len)
{
    if (len < 44 || memcmp(blob, "BRR4", 4) != 0) {
        return false;
    }
    d->n_rates     = rd_u32(blob + 4);
    d->n_profiles  = rd_u32(blob + 8);
    d->n_rooms     = rd_u32(blob + 12);
    d->n_ch        = rd_u32(blob + 16);
    d->direct_taps = rd_u32(blob + 20);
    d->er_taps     = rd_u32(blob + 24);
    d->predelay    = rd_u32(blob + 28);
    d->n_sets      = rd_u32(blob + 32);
    d->n_top       = rd_u32(blob + 36);
    d->top_er_taps = rd_u32(blob + 40);

    const uint32_t n_all = d->n_ch + d->n_top;
    const uint8_t *p = blob + 44;
    d->rates  = p;  p += 4U * d->n_rates;
    d->er_set = p;  p += 4U * d->n_profiles;
    d->rooms  = p;  p += sizeof(brir_room_info_t) * d->n_sets * d->n_rooms;
    d->center = p;  p += sizeof(center_eq_info_t) * d->n_profiles;
    d->toa    = p;  p += 4U * d->n_profiles * n_all * 2U;
    if ((size_t)(p - blob) + 4U > len || d->direct_taps % BFP_BLOCK != 0U || d->er_taps % BFP_BLOCK != 0U ||
        d->top_er_taps % BFP_BLOCK != 0U) {
        return false;
    }
    const uint32_t n_idx = d->n_profiles * n_all * 2U;
    d->n_direct = rd_u32(p);    p += 4;
    d->direct_idx = p;          p += 2U * n_idx;
    d->direct = p;  p += (size_t)d->n_rates * d->n_direct * PACKED(d->direct_taps);
    d->er     = p;  p += (size_t)d->n_rates * d->n_sets * d->n_rooms * d->n_ch * 2U * PACKED(d->er_taps);
    d->er_top = p;  p += (size_t)d->n_rates * d->n_sets * d->n_rooms * d->n_top * 2U * PACKED(d->top_er_taps);
    if ((size_t)(p - blob) > len) {       // 內嵌工具可能在尾端補位元組
        return false;
    }
    for (uint32_t i = 0; i < n_idx; i++) {
        if ((d->direct_idx[2U * i] | (uint32_t)d->direct_idx[2U * i + 1U] << 8) >= d->n_direct) {
            return false;
        }
    }
    for (uint32_t i = 0; i < d->n_profiles; i++) {
        if (rd_u32(d->er_set + 4U * i) >= d->n_sets) {
            return false;
        }
    }
    return true;
}

int brir_data_rate_index(const brir_data_t *d, uint32_t fs)
{
    for (uint32_t i = 0; i < d->n_rates; i++) {
        if (rd_u32(d->rates + 4U * i) == fs) {
            return (int)i;
        }
    }
    return -1;
}

// 該 Profile 與房間對應的早期反射索引
static size_t er_index(const brir_data_t *d, uint32_t profile, uint32_t room)
{
    return rd_u32(d->er_set + 4U * profile) * d->n_rooms + room;
}

void brir_data_room(const brir_data_t *d, uint32_t profile, uint32_t room, brir_room_info_t *out)
{
    memcpy(out, d->rooms + sizeof(*out) * er_index(d, profile, room), sizeof(*out));
}

void brir_data_center(const brir_data_t *d, uint32_t profile, center_eq_info_t *out)
{
    memcpy(out, d->center + sizeof(*out) * profile, sizeof(*out));
}

float brir_data_toa(const brir_data_t *d, uint32_t profile, uint32_t ch, uint32_t ear)
{
    float v;
    memcpy(&v, d->toa + 4U * ((profile * (d->n_ch + d->n_top) + ch) * 2U + ear), 4);
    return v;
}

void brir_data_direct(const brir_data_t *d, uint32_t rate, uint32_t profile, uint32_t ch, uint32_t ear, float *out)
{
    const uint8_t *i = d->direct_idx + 2U * ((profile * (d->n_ch + d->n_top) + ch) * 2U + ear);
    const size_t idx = rate * d->n_direct + (i[0] | (uint32_t)i[1] << 8);
    unpack(d->direct + idx * PACKED(d->direct_taps), d->direct_taps, out);
}

void brir_data_er(const brir_data_t *d, uint32_t rate, uint32_t profile, uint32_t room, uint32_t ch, uint32_t ear, float *out)
{
    const bool top = ch >= d->n_ch;
    const uint32_t n = top ? d->n_top : d->n_ch, taps = top ? d->top_er_taps : d->er_taps;
    const size_t idx = ((rate * d->n_sets * d->n_rooms + er_index(d, profile, room)) * n + (top ? ch - d->n_ch : ch)) * 2U + ear;
    unpack((top ? d->er_top : d->er) + idx * PACKED(taps), taps, out);
}
