#include "brir_data.h"

#include <string.h>

// 內嵌資料不保證 4-byte 對齊，一律以 memcpy 讀取
static uint32_t rd_u32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

bool brir_data_open(brir_data_t *d, const uint8_t *blob, size_t len)
{
    if (len < 36 || memcmp(blob, "BRR2", 4) != 0) {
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

    const uint8_t *p = blob + 36;
    d->rates  = p;  p += 4U * d->n_rates;
    d->er_set = p;  p += 4U * d->n_profiles;
    d->rooms  = p;  p += sizeof(brir_room_info_t) * d->n_sets * d->n_rooms;
    d->toa    = p;  p += 4U * d->n_profiles * d->n_ch * 2U;
    d->direct = p;  p += 4U * d->n_rates * d->n_profiles * d->n_ch * 2U * d->direct_taps;
    d->er     = p;  p += 4U * d->n_rates * d->n_sets * d->n_rooms * d->n_ch * 2U * d->er_taps;
    if ((size_t)(p - blob) > len) {       // 內嵌工具可能在尾端補位元組
        return false;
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

float brir_data_toa(const brir_data_t *d, uint32_t profile, uint32_t ch, uint32_t ear)
{
    float v;
    memcpy(&v, d->toa + 4U * ((profile * d->n_ch + ch) * 2U + ear), 4);
    return v;
}

void brir_data_direct(const brir_data_t *d, uint32_t rate, uint32_t profile, uint32_t ch, uint32_t ear, float *out)
{
    const size_t idx = ((rate * d->n_profiles + profile) * d->n_ch + ch) * 2U + ear;
    memcpy(out, d->direct + 4U * idx * d->direct_taps, 4U * d->direct_taps);
}

void brir_data_er(const brir_data_t *d, uint32_t rate, uint32_t profile, uint32_t room, uint32_t ch, uint32_t ear, float *out)
{
    const size_t idx = ((rate * d->n_sets * d->n_rooms + er_index(d, profile, room)) * d->n_ch + ch) * 2U + ear;
    memcpy(out, d->er + 4U * idx * d->er_taps, 4U * d->er_taps);
}
