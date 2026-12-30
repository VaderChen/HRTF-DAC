#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// AirPlay 收訊引擎。前半部的型別與函式名稱由 ap2_core 的 RTSP 伺服器規定，不可更改

#define AP2_BUFFERED_AUDIO_ADVERTISED_BYTES (6U * 1024U * 1024U)    // 告訴傳送端可以預先送多少

typedef struct {
    char codec[32];
    int  sample_rate, channels, bits_per_sample, frame_size;
} sound_format_t;

typedef enum { SOUND_CIPHER_NONE, SOUND_CIPHER_CHACHA20_POLY1305 } sound_cipher_type_t;
typedef struct {
    sound_cipher_type_t type;
    uint8_t key[32], iv[16];
    size_t  key_len;
} sound_cipher_t;

typedef enum { SOUND_STREAM_NONE = 0, SOUND_STREAM_REALTIME = 96, SOUND_STREAM_BUFFERED = 103 } sound_stream_t;

void      sound_engine_set_stream_type(sound_stream_t type);
void      sound_engine_set_format(const sound_format_t *format);
void      sound_engine_set_encryption(const sound_cipher_t *cipher);
esp_err_t sound_engine_start_stream(uint16_t data_port, uint16_t control_port, uint16_t tcp_port);
esp_err_t sound_engine_start_buffered(uint16_t tcp_port);
uint16_t  sound_engine_get_buffered_port(void);
void      sound_engine_stop(void);
void      sound_engine_set_client_control(uint32_t client_ip, uint16_t client_control_port);
void      sound_engine_set_playout_latency_samples(uint32_t latency_samples);
void      sound_engine_set_playing(bool playing);
void      sound_engine_pause(void);
void      sound_engine_set_anchor_time(uint64_t clock_id, uint64_t network_time_ns, uint32_t rtp_time);
void      sound_engine_set_immediate_flush(uint32_t until_seq, uint32_t until_ts);
esp_err_t sound_engine_set_deferred_flush_range(uint32_t from_seq, uint32_t from_ts, uint32_t until_seq, uint32_t until_ts, bool timestamps_valid);
void      sound_engine_realtime_flush_to_rtp(uint32_t flush_rtp);
void      sound_engine_set_volume_q15(int32_t volume_q15);          // 由 airplay.c 實作

// --- 以下供本專案使用 ---
typedef struct {
    sound_stream_t type;
    const char *codec;
    uint32_t rate, bits;
    bool     playing, clock_ready;
    float    pcm_ms;                // 已解碼、尚未播放
    uint32_t fifo_kb;               // 已收到、尚未解碼 (緩衝串流)
    uint32_t packets, late, bad;    // 收到、太晚到、解密或解碼失敗
    uint32_t gaps;                  // 播放時沒有資料的幀數
    uint32_t resyncs;               // 時間對不上而重新對齊
    uint32_t lost, recovered;       // 即時串流：遺失與補回的封包
} sound_stats_t;

esp_err_t sound_engine_init(void);
uint32_t  sound_engine_rate(void);
void      sound_engine_get_stats(sound_stats_t *s);

// 依 Apple 時鐘取出「此刻應送出」的聲音，最多 max 幀；沒有要送的回傳 0。
// *active：是否正在播放 (包含即將開始前的靜音)
uint32_t  sound_engine_pull(int32_t (*dst)[2], uint32_t max, bool *active);
