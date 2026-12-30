#pragma once

#include <stdbool.h>
#include <stdint.h>

// AirPlay 2 的收訊規則，不含系統呼叫，可在電腦上測試

// =============================================================================
// 清除 (FLUSHBUFFERED)：換歌、拖曳進度時，依封包序號決定哪些壓縮封包要丟棄
// =============================================================================
#define AIR_FLUSH_MAX 10U

typedef struct {
    bool     now, ranged;               // 立即清除中、區段清除中
    uint32_t now_until, ranged_until;
    uint32_t count;
    struct { uint32_t from, until; } later[AIR_FLUSH_MAX];
} air_flush_t;

void air_flush_reset(air_flush_t *f);
void air_flush_now(air_flush_t *f, uint32_t until_seq);         // 丟到 until_seq 之前；0 = 沒有要丟的
bool air_flush_later(air_flush_t *f, uint32_t from_seq, uint32_t until_seq);
bool air_flush_drops(air_flush_t *f, uint32_t seq);             // 每個封包依序詢問；同一封包可重複詢問

// =============================================================================
// 遺失補送 (即時串流，UDP)
// =============================================================================
#define AIR_RTX_WINDOW 512U             // 2 的冪次，352 幀 x 512 約 4 秒

typedef struct {
    bool     started;
    uint16_t newest;
    uint32_t lost, recovered, requested;
    struct { bool missing; uint32_t since_ms, asked_ms; uint8_t asked; } slot[AIR_RTX_WINDOW];
} air_rtx_t;

void air_rtx_reset(air_rtx_t *r);
void air_rtx_received(air_rtx_t *r, uint16_t seq, uint32_t now_ms);
// 取出下一段該要求補送的封包；oldest 之前的已來不及播放，放棄。沒有時回傳 0
uint32_t air_rtx_due(air_rtx_t *r, uint16_t oldest, uint32_t now_ms, uint16_t *first);
void air_rtx_request(uint8_t out[8], uint16_t request_seq, uint16_t first, uint16_t count);

// =============================================================================
// 時間對齊：傳送端宣告「時間戳 rtp 在 Apple 時間 apple_ns 播放」
// =============================================================================
typedef struct {
    bool     valid;
    uint64_t clock_id;
    int64_t  apple_ns;
    uint32_t rtp;
} air_anchor_t;

// Apple 時間 now_ns 時應播放的時間戳；相差超過 24 小時視為無效
bool air_target_rtp(const air_anchor_t *a, int64_t now_ns, uint32_t rate, uint32_t latency, uint32_t *rtp);

// =============================================================================
// 封包解析
// =============================================================================
typedef struct { uint32_t seq, rtp, ssrc; } air_header_t;

uint32_t     air_be16(const uint8_t *p);
uint32_t     air_be32(const uint8_t *p);
uint64_t     air_be64(const uint8_t *p);
air_header_t air_parse_header(const uint8_t *p);                // 緩衝串流的 12 位元組檔頭
uint32_t     air_rtp_payload(const uint8_t *p, uint32_t len);   // 即時串流音訊資料的起點，格式不對時為 0
bool         air_parse_anchor(const uint8_t *p, uint32_t len, air_anchor_t *a);    // 控制封包 PT 87

typedef enum { AIR_CODEC_ALAC, AIR_CODEC_AAC } air_codec_t;
typedef struct {
    air_codec_t codec;
    uint32_t    rate, bits, frames;     // frames：每個封包的幀數
} air_format_t;

bool air_format_from_ssrc(uint32_t ssrc, air_format_t *f);
void air_alac_cookie(uint8_t out[24], const air_format_t *f);
void air_adts_header(uint8_t out[7], uint32_t rate, uint32_t payload_len);
