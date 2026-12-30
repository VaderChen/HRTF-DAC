#include "air_decode.h"

#include <string.h>
#include "decoder/impl/esp_aac_dec.h"
#include "decoder/impl/esp_alac_dec.h"
#include "esp_log.h"

static const char *TAG = "decode";

void air_decoder_close(air_decoder_t *d)
{
    if (d->h) {
        (void)(d->fmt.codec == AIR_CODEC_AAC ? esp_aac_dec_close(d->h) : esp_alac_dec_close(d->h));
        d->h = NULL;
    }
}

void air_decoder_reset(air_decoder_t *d)
{
    if (d->h) {
        (void)(d->fmt.codec == AIR_CODEC_AAC ? esp_aac_dec_reset(d->h) : esp_alac_dec_reset(d->h));
    }
}

static bool open_as(air_decoder_t *d, const air_format_t *fmt)
{
    esp_audio_err_t err;
    air_decoder_close(d);
    d->fmt = *fmt;
    if (fmt->codec == AIR_CODEC_AAC) {
        esp_aac_dec_cfg_t cfg = ESP_AAC_DEC_CONFIG_DEFAULT();
        cfg.sample_rate = (int32_t)fmt->rate;
        cfg.channel = 2;
        err = esp_aac_dec_open(&cfg, sizeof(cfg), &d->h);
    } else {
        uint8_t cookie[24];
        air_alac_cookie(cookie, fmt);
        esp_alac_dec_cfg_t cfg = { .codec_spec_info = cookie, .spec_info_len = sizeof(cookie) };
        err = esp_alac_dec_open(&cfg, sizeof(cfg), &d->h);
    }
    if (err != ESP_AUDIO_ERR_OK) {
        ESP_LOGE(TAG, "open %s: %d", fmt->codec == AIR_CODEC_AAC ? "AAC" : "ALAC", (int)err);
        d->h = NULL;
        return false;
    }
    return true;
}

uint32_t air_decoder_run(air_decoder_t *d, const air_format_t *fmt, uint8_t *au, uint32_t len, uint8_t *pcm, uint32_t cap)
{
    if ((!d->h || memcmp(&d->fmt, fmt, sizeof(*fmt)) != 0) && !open_as(d, fmt)) {
        return 0;
    }
    if (fmt->codec == AIR_CODEC_AAC) {
        au -= 7;
        air_adts_header(au, fmt->rate, len);
        len += 7U;
    }
    esp_audio_dec_in_raw_t raw = { .buffer = au, .len = len };
    esp_audio_dec_out_frame_t out = { .buffer = pcm, .len = cap };
    esp_audio_dec_info_t info = { 0 };
    const esp_audio_err_t err = fmt->codec == AIR_CODEC_AAC ? esp_aac_dec_decode(d->h, &raw, &out, &info)
                                                            : esp_alac_dec_decode(d->h, &raw, &out, &info);
    // 解碼器沒有回報的欄位為 0，以封包格式為準
    d->bits = info.bits_per_sample ? info.bits_per_sample : fmt->bits;
    d->channels = info.channel ? info.channel : 2U;
    const uint32_t frame = d->channels * d->bits / 8U;
    if (err != ESP_AUDIO_ERR_OK || (d->bits != 16U && d->bits != 24U) || d->channels > 2U || out.decoded_size > cap ||
        out.decoded_size % frame != 0U || (info.sample_rate && info.sample_rate != fmt->rate)) {
        air_decoder_reset(d);
        return 0;
    }
    return out.decoded_size / frame;
}
