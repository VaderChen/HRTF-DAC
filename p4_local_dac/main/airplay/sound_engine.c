#include "sound_engine.h"

#include <errno.h>
#include <stdatomic.h>
#include <string.h>
#include "air_decode.h"
#include "air_rules.h"
#include "ap2_audio_crypto.h"
#include "app_config.h"
#include "apple_clock.h"
#include "byte_fifo.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "pcm_store.h"
#include "socket_utils.h"

static const char *TAG = "engine";

#define FIFO_BYTES      (8U * 1024U * 1024U)    // 2 的冪次，需大於 AP2_BUFFERED_AUDIO_ADVERTISED_BYTES
#define PCM_FRAMES      (1U << 18)              // 48 kHz 約 5.4 秒
#define PCM_KEEP_FRAMES 24000U                  // 播過的保留 0.5 秒：暫停後會從稍早的位置繼續
#define PCM_AHEAD_MS    2000U                   // 緩衝串流預先解碼的長度
#define PACKET_MAX      8192U
#define LATE_FRAMES     2048U                   // 過期超過兩個封包才跳過；較近的仍解碼，讓後續封包正確銜接

// 送進 ring 之後，到聲音從 DAC 出來的延遲：ring 水位 + 限幅器前視 + I2S DMA + 重取樣 (改變輸出取樣率時相差約 2 ms)
#define OUTPUT_FRAMES   (RING_BUF_PREFILL_FRAMES + 70U + I2S_DMA_DESC_NUM * I2S_DMA_FRAME_NUM + 80U)
#define RESYNC_MS       50U                     // 誤差超過時直接跳到正確位置，較小的由漂移補償慢慢修正

#define RX_TASK_PRIORITY     12
#define DECODE_TASK_PRIORITY 10
#define TASK_CORE            0
#define RX_TASK_STACK        10240              // 即時串流在此任務解碼
#define DECODE_TASK_STACK    10240

static struct {
    SemaphoreHandle_t lock;                     // 保護以下欄位與 pcm；持有時間需短，播放任務也會用到
    sound_stream_t type;
    uint8_t  key[32];
    bool     encrypted;
    air_format_t fmt;                           // 目前播放的格式
    bool     playing;
    air_anchor_t anchor;
    uint32_t latency;
    bool     gated;                             // 開始播放前：gate 之前的時間戳為靜音
    uint32_t gate;
    air_flush_t flush;
    pcm_store_t pcm;
    bool     pos_valid;
    uint32_t pos;                               // 下一個要播放的時間戳
    uint32_t client_ip;
    struct sockaddr_in client_control;

    SemaphoreHandle_t work;                     // 解碼中持有：重置 FIFO 前需先取得
    byte_fifo_t fifo;
    _Atomic bool run;                           // 收訊任務應繼續
    SemaphoreHandle_t stopped;
    int      listen_fd, data_fd, control_fd;
    uint16_t port;
    TaskHandle_t rx_task, decode_task;
} s;

static _Atomic uint32_t s_rate = AUDIO_RATE_DEFAULT;
static _Atomic uint32_t s_packets, s_late, s_bad, s_gaps, s_resyncs;
static _Atomic bool     s_clock_ready;
static air_rtx_t       *s_rtx;                  // 只由收訊任務使用
static uint8_t *s_packet, *s_plain, *s_pcm;     // 收訊或解碼任務使用，兩者不會同時解碼
static air_decoder_t    s_dec;

#define LOCK()   xSemaphoreTake(s.lock, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(s.lock)
#define COUNT(x) atomic_fetch_add_explicit(&(x), 1U, memory_order_relaxed)

// 以下三個函式在持有 s.lock 時呼叫
static void drop_pcm(void)
{
    pcm_store_reset(&s.pcm);
    s.pos_valid = false;
}

static void set_format(const air_format_t *f)
{
    if (f->rate != s.fmt.rate) {
        drop_pcm();
    }
    s.fmt = *f;
    atomic_store(&s_rate, f->rate);
}

static void move_to(uint32_t pos)
{
    s.pos = pos;
    s.pos_valid = true;
    pcm_store_set_base(&s.pcm, pos - PCM_KEEP_FRAMES);
}

// =============================================================================
// 解碼並存入 (兩種串流共用)
// =============================================================================

// s_plain 前 8 位元組保留給 ADTS 檔頭
#define PLAIN (s_plain + 8)

static bool decode_store(const air_format_t *f, uint32_t rtp, uint32_t len)
{
    const uint32_t n = air_decoder_run(&s_dec, f, PLAIN, len, s_pcm, AIR_PCM_MAX_BYTES);
    if (n == 0U) {
        COUNT(s_bad);
        return false;
    }
    LOCK();
    if (s.pcm.empty && s.pos_valid) {
        pcm_store_write(&s.pcm, s.pos, s_pcm, 0, 2, 2);     // 以播放位置為準，避免遲到的第一個封包決定視窗
        pcm_store_set_base(&s.pcm, s.pos - PCM_KEEP_FRAMES);
    }
    if (!s.pos_valid && !s.pcm.empty && s.type == SOUND_STREAM_REALTIME && (int32_t)(rtp + n - s.pcm.base) > (int32_t)s.pcm.cap) {
        pcm_store_set_base(&s.pcm, rtp + n - s.pcm.cap);    // 時鐘尚未就緒：保留最新的
    }
    pcm_store_write(&s.pcm, rtp, s_pcm, n, s_dec.bits / 8U, s_dec.channels);
    UNLOCK();
    COUNT(s_packets);
    return true;
}

// =============================================================================
// 緩衝串流：TCP -> FIFO -> 解碼
// =============================================================================
static bool     s_have;                 // s_packet 有一個等待處理的封包
static bool     s_opened;               // 該封包已解密到 PLAIN
static uint32_t s_len, s_plain_len;
static bool     s_skipped;
static _Atomic bool s_desync;               // 長度欄位不合理：要求重新連線

// 處理一個封包；沒有可做的事時回傳 false
static bool buffered_step(void)
{
    if (!s_have) {
        uint8_t b[2];
        const uint32_t level = byte_fifo_level(&s.fifo);
        if (s_desync || level < 2U) {
            return false;
        }
        byte_fifo_peek(&s.fifo, 0, b, 2);
        const uint32_t len = air_be16(b);
        if (len < 14U || len > PACKET_MAX) {
            ESP_LOGE(TAG, "packet length %u, dropping the connection", (unsigned)len);
            s_desync = true;
            return false;
        }
        if (level < len) {
            return false;
        }
        s_len = len - 2U;
        byte_fifo_peek(&s.fifo, 2, s_packet, s_len);
        byte_fifo_skip(&s.fifo, len);
        s_have = true;
        s_opened = false;
    }

    const air_header_t h = air_parse_header(s_packet);
    air_format_t f;
    LOCK();
    const bool drop = air_flush_drops(&s.flush, h.seq);
    if (!air_format_from_ssrc(h.ssrc, &f)) {
        f = s.fmt;
    }
    const bool same_rate = f.rate == s.fmt.rate;
    const uint32_t from = s.pos_valid ? s.pos : s.pcm.base;
    const bool     started = s.pos_valid || !s.pcm.empty;
    const int32_t  ahead = (int32_t)(h.rtp - from);
    const bool     drained = !started || !s.playing || (int32_t)(s.pcm.end - from) <= 0;
    UNLOCK();

    if (drop) {
        s_have = false;
        s_skipped = true;
        return true;
    }
    if (same_rate && started) {
        if (ahead + (int32_t)f.frames < -(int32_t)LATE_FRAMES) {
            s_have = false;
            s_skipped = true;
            COUNT(s_late);
            return true;
        }
        if (ahead > (int32_t)(f.rate / 1000U * PCM_AHEAD_MS)) {
            return false;               // 已預先解碼足夠長度
        }
    }
    if (!s_opened) {
        const int n = ap2_audio_decrypt_buffered(s.encrypted ? s.key : NULL, s_packet, s_len, PLAIN, PACKET_MAX);
        if (n <= 0) {
            s_have = false;
            s_skipped = true;
            COUNT(s_bad);
            return true;
        }
        s_plain_len = (uint32_t)n;
        s_opened = true;
    }
    if (!same_rate) {                   // 通過驗證的封包才能改變取樣率
        if (!drained) {
            return false;               // 先播完舊取樣率的內容
        }
        LOCK();
        ESP_LOGI(TAG, "sample rate %u -> %u Hz", (unsigned)s.fmt.rate, (unsigned)f.rate);
        if (s.anchor.valid && s.playing && started) {       // 舊內容結束的時刻 = 新內容開始的時刻
            const int64_t n = (int32_t)(s.pcm.end - s.anchor.rtp) + (int64_t)s.latency;
            s.anchor.apple_ns += n * 1000000000LL / (int64_t)s.fmt.rate;
            s.anchor.rtp = h.rtp;
            s.gated = true;
            s.gate = h.rtp;
        }
        set_format(&f);
        UNLOCK();
    } else if (memcmp(&f, &s.fmt, sizeof(f)) != 0) {
        LOCK();
        set_format(&f);
        UNLOCK();
    }
    if (s_skipped) {
        air_decoder_reset(&s_dec);
        s_skipped = false;
    }
    (void)decode_store(&f, h.rtp, s_plain_len);
    s_have = false;
    return true;
}

static void decode_task(void *arg)
{
    (void)arg;
    for (;;) {
        bool busy = false;
        xSemaphoreTake(s.work, portMAX_DELAY);
        if (s.run && s.type == SOUND_STREAM_BUFFERED) {
            busy = buffered_step();
        }
        xSemaphoreGive(s.work);
        if (!busy) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10));
        }
    }
}

static void buffered_reset(void)
{
    xSemaphoreTake(s.work, portMAX_DELAY);
    byte_fifo_reset(&s.fifo);
    s_have = s_desync = false;
    s_skipped = true;
    xSemaphoreGive(s.work);
}

static void run_buffered(void)
{
    int conn = -1;
    while (s.run) {
        if (conn < 0) {
            fd_set fds;
            struct timeval tv = { .tv_usec = 50000 };
            FD_ZERO(&fds);
            FD_SET(s.listen_fd, &fds);
            if (select(s.listen_fd + 1, &fds, NULL, NULL, &tv) <= 0) {
                continue;
            }
            conn = accept(s.listen_fd, NULL, NULL);
            if (conn < 0) {
                continue;
            }
            setsockopt(conn, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            buffered_reset();
            continue;
        }
        if (s_desync) {
            close(conn);
            conn = -1;
            buffered_reset();
            continue;
        }
        uint32_t space;
        uint8_t *dst = byte_fifo_space(&s.fifo, &space);
        if (space == 0U) {
            vTaskDelay(pdMS_TO_TICKS(20));      // FIFO 已滿：TCP 會讓傳送端暫停
            continue;
        }
        const ssize_t n = recv(conn, dst, space < 16384U ? space : 16384U, 0);
        if (n > 0) {
            byte_fifo_commit(&s.fifo, (uint32_t)n);
            xTaskNotifyGive(s.decode_task);
        } else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
            close(conn);
            conn = -1;                          // 已收到的繼續播放
        }
    }
    if (conn >= 0) {
        close(conn);
    }
}

// =============================================================================
// 即時串流：UDP，收到就解碼；依時間戳存放，不需要重新排序
// =============================================================================
static uint32_t s_newest_rtp;

static void realtime_audio(const uint8_t *p, uint32_t len)
{
    const uint32_t off = air_rtp_payload(p, len);
    if (off == 0U) {
        return;
    }
    const uint16_t seq = (uint16_t)air_be16(p + 2);
    const uint32_t rtp = air_be32(p + 4);
    const int n = ap2_audio_decrypt_rtp(s.encrypted ? s.key : NULL, p + off, len - off, PLAIN, PACKET_MAX, p, len);
    if (n <= 0) {
        COUNT(s_bad);
        return;
    }
    const bool newest = !s_rtx->started || (int16_t)(seq - s_rtx->newest) > 0;
    air_rtx_received(s_rtx, seq, (uint32_t)(esp_timer_get_time() / 1000));
    if (newest) {
        s_newest_rtp = rtp;
    }
    LOCK();
    const air_format_t f = s.fmt;
    const bool late = s.pos_valid && (int32_t)(rtp + f.frames - s.pos) <= 0;
    UNLOCK();
    if (late) {
        COUNT(s_late);
        return;
    }
    (void)decode_store(&f, rtp, (uint32_t)n);
}

static void request_missing(int fd, uint16_t *request_seq)
{
    LOCK();
    const struct sockaddr_in to = s.client_control;
    const uint32_t pos = s.pos_valid ? s.pos : s.pcm.base, frames = s.fmt.frames, margin = s.fmt.rate / 10U;
    const bool known = s.pos_valid || !s.pcm.empty;
    UNLOCK();
    if (to.sin_port == 0 || !known || frames == 0U) {
        return;
    }
    // 換算成「還來得及播放」的最早封包：至少提早 0.1 秒
    int32_t back = (int32_t)(s_newest_rtp - (pos + margin)) / (int32_t)frames;
    back = back < 0 ? 0 : (back > (int32_t)AIR_RTX_WINDOW ? (int32_t)AIR_RTX_WINDOW : back);
    uint16_t first;
    uint32_t n;
    while ((n = air_rtx_due(s_rtx, (uint16_t)(s_rtx->newest - back), (uint32_t)(esp_timer_get_time() / 1000), &first)) > 0U) {
        uint8_t q[8];
        air_rtx_request(q, ++*request_seq, first, (uint16_t)n);
        sendto(fd, q, sizeof(q), 0, (const struct sockaddr *)&to, sizeof(to));
    }
}

static void run_realtime(void)
{
    uint16_t request_seq = 0;
    int64_t next_check = 0;
    const int top = (s.data_fd > s.control_fd ? s.data_fd : s.control_fd) + 1;
    air_rtx_reset(s_rtx);
    while (s.run) {
        LOCK();
        const uint32_t client_ip = s.client_ip;
        UNLOCK();
        fd_set fds;
        struct timeval tv = { .tv_usec = 20000 };
        FD_ZERO(&fds);
        FD_SET(s.data_fd, &fds);
        FD_SET(s.control_fd, &fds);
        if (select(top, &fds, NULL, NULL, &tv) > 0) {
            for (int k = 0; k < 2; k++) {
                const int fd = k ? s.control_fd : s.data_fd;
                struct sockaddr_in src = { 0 };
                socklen_t sl = sizeof(src);
                ssize_t n;
                if (!FD_ISSET(fd, &fds)) {
                    continue;
                }
                n = recvfrom(fd, s_packet, PACKET_MAX, MSG_DONTWAIT, (struct sockaddr *)&src, &sl);
                if (n < 4 || (client_ip && src.sin_addr.s_addr != client_ip)) {        // 只接受建立工作階段的裝置
                    continue;
                }
                air_anchor_t a;
                if (k == 0) {
                    realtime_audio(s_packet, (uint32_t)n);
                } else if ((s_packet[1] & 0x7FU) == 86U) {      // 補送的封包：前面多 4 位元組
                    realtime_audio(s_packet + 4, (uint32_t)n - 4U);
                } else if (air_parse_anchor(s_packet, (uint32_t)n, &a)) {
                    LOCK();
                    if (!s.anchor.valid && !s.pcm.empty) {      // 剛開始：第一個封包之前為靜音
                        s.gated = true;
                        s.gate = s.pcm.base;
                    }
                    s.anchor = a;
                    UNLOCK();
                }
            }
        }
        const int64_t now = esp_timer_get_time();
        if (now >= next_check) {
            next_check = now + 20000;
            request_missing(s.control_fd, &request_seq);
        }
    }
}

static void rx_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);     // 即使已要求停止也要走完，才會關閉連線並回報
        if (s.type == SOUND_STREAM_REALTIME) {
            run_realtime();
        } else {
            run_buffered();
        }
        int *const fds[] = { &s.listen_fd, &s.data_fd, &s.control_fd };
        for (size_t i = 0; i < sizeof(fds) / sizeof(fds[0]); i++) {
            if (*fds[i] >= 0) {
                close(*fds[i]);
                *fds[i] = -1;
            }
        }
        xSemaphoreGive(s.stopped);
    }
}

// =============================================================================
// 播放端：由 air_source.c 每毫秒呼叫
// =============================================================================
uint32_t sound_engine_pull(int32_t (*dst)[2], uint32_t max, bool *active)
{
    static apple_clock_line_t line;         // 最近一次有效的時鐘；主時鐘更換期間沿用
    static int32_t last[2];
    static float   gain;
    static uint32_t tail;
    apple_clock_line_t now_line;
    apple_clock_get(&now_line);

    LOCK();
    if (s.anchor.valid && now_line.ready && now_line.grandmaster_clock_id == s.anchor.clock_id) {
        line = now_line;
    }
    const uint32_t rate = s.fmt.rate;
    uint32_t want = 0, n = 0;
    bool on = s.playing && s.anchor.valid && line.grandmaster_clock_id == s.anchor.clock_id && line.base_apple_ns != 0;
    atomic_store_explicit(&s_clock_ready, now_line.ready, memory_order_relaxed);
    if (on) {
        const int64_t at = esp_timer_get_time() * 1000LL + (int64_t)OUTPUT_FRAMES * 1000000000LL / (int64_t)rate;
        on = air_target_rtp(&s.anchor, apple_clock_at(&line, at), rate, s.latency, &want);
    }
    if (on) {
        const int32_t jump = (int32_t)(rate / 1000U * RESYNC_MS);
        int32_t d = (int32_t)(want - s.pos);
        if (!s.pos_valid || d > jump || d < -jump) {
            if (s.pos_valid && !s.gated) {
                COUNT(s_resyncs);
            }
            move_to(want - max);
            d = (int32_t)max;
        }
        n = d <= 0 ? 0U : ((uint32_t)d < max ? (uint32_t)d : max);
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t t = s.pos + i;
            if (s.gated && (int32_t)(t - s.gate) >= 0) {
                s.gated = false;
            }
            int32_t v[2];
            if (!s.gated && pcm_store_get(&s.pcm, t, v)) {
                gain = gain < 1.0f ? gain + 1.0f / 64.0f : 1.0f;
                last[0] = gain < 1.0f ? (int32_t)((float)v[0] * gain) : v[0];
                last[1] = gain < 1.0f ? (int32_t)((float)v[1] * gain) : v[1];
            } else {                        // 沒有資料：由最後的樣本平滑歸零，避免爆音
                if (!s.gated) {
                    COUNT(s_gaps);
                }
                gain = 0.0f;
                last[0] -= last[0] / 32;
                last[1] -= last[1] / 32;
            }
            dst[i][0] = last[0];
            dst[i][1] = last[1];
        }
        if (n > 0U) {
            move_to(s.pos + n);
        }
        tail = 512;
    }
    UNLOCK();

    if (!on && tail > 0U) {                 // 停止或暫停：補一小段歸零的尾音再停止送資料
        n = tail < max ? tail : max;
        tail -= n;
        for (uint32_t i = 0; i < n; i++) {
            last[0] -= last[0] / 32;
            last[1] -= last[1] / 32;
            dst[i][0] = last[0];
            dst[i][1] = last[1];
        }
        if (tail == 0U) {
            last[0] = last[1] = 0;
            gain = 0.0f;
        }
    }
    *active = on;
    return n;
}

uint32_t sound_engine_rate(void) { return atomic_load(&s_rate); }

void sound_engine_get_stats(sound_stats_t *o)
{
    LOCK();
    const int32_t left = s.pcm.empty ? 0 : (int32_t)(s.pcm.end - (s.pos_valid ? s.pos : s.pcm.base));
    *o = (sound_stats_t){
        .type = s.type, .codec = s.fmt.codec == AIR_CODEC_AAC ? "AAC" : "ALAC", .rate = s.fmt.rate, .bits = s.fmt.bits,
        .playing = s.playing, .pcm_ms = left > 0 ? 1000.0f * (float)left / (float)s.fmt.rate : 0.0f,
    };
    UNLOCK();
    o->clock_ready = atomic_load(&s_clock_ready);
    o->fifo_kb = o->type == SOUND_STREAM_BUFFERED ? byte_fifo_level(&s.fifo) / 1024U : 0U;
    o->packets = atomic_load(&s_packets);
    o->late = atomic_load(&s_late);
    o->bad = atomic_load(&s_bad);
    o->gaps = atomic_load(&s_gaps);
    o->resyncs = atomic_load(&s_resyncs);
    o->lost = s_rtx->lost;
    o->recovered = s_rtx->recovered;
}

// =============================================================================
// RTSP 伺服器呼叫的函式
// =============================================================================
esp_err_t sound_engine_init(void)
{
    s.listen_fd = s.data_fd = s.control_fd = -1;
    s.fmt = (air_format_t){ AIR_CODEC_ALAC, AUDIO_RATE_DEFAULT, 16, 352 };
    s.lock = xSemaphoreCreateMutex();
    s.work = xSemaphoreCreateMutex();
    s.stopped = xSemaphoreCreateBinary();
    s.fifo.mem = heap_caps_malloc(FIFO_BYTES, MALLOC_CAP_SPIRAM);
    s.fifo.cap = FIFO_BYTES;
    int32_t (*pcm)[2] = heap_caps_malloc(PCM_FRAMES * sizeof(*pcm), MALLOC_CAP_SPIRAM);
    s_packet = heap_caps_malloc(PACKET_MAX, MALLOC_CAP_SPIRAM);
    s_plain = heap_caps_malloc(PACKET_MAX + 8U, MALLOC_CAP_SPIRAM);
    s_pcm = heap_caps_malloc(AIR_PCM_MAX_BYTES, MALLOC_CAP_SPIRAM);
    s_rtx = heap_caps_calloc(1, sizeof(*s_rtx), MALLOC_CAP_SPIRAM);
    if (!s.lock || !s.work || !s.stopped || !s.fifo.mem || !pcm || !s_packet || !s_plain || !s_pcm || !s_rtx) {
        return ESP_ERR_NO_MEM;
    }
    pcm_store_init(&s.pcm, pcm, PCM_FRAMES);
    // 內部記憶體要留給 Wi-Fi；這兩個任務不寫 flash，堆疊可以放 PSRAM
    if (xTaskCreatePinnedToCoreWithCaps(rx_task, "air_rx", RX_TASK_STACK, NULL, RX_TASK_PRIORITY, &s.rx_task, TASK_CORE, MALLOC_CAP_SPIRAM) != pdPASS ||
        xTaskCreatePinnedToCoreWithCaps(decode_task, "air_dec", DECODE_TASK_STACK, NULL, DECODE_TASK_PRIORITY, &s.decode_task, TASK_CORE,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void sound_engine_set_stream_type(sound_stream_t type)
{
    sound_engine_stop();
    xSemaphoreTake(s.work, portMAX_DELAY);      // 解碼任務會讀取
    LOCK();
    s.type = type;
    UNLOCK();
    xSemaphoreGive(s.work);
}

void sound_engine_set_format(const sound_format_t *f)
{
    const air_format_t fmt = {
        .codec = strstr(f->codec, "AAC") || strstr(f->codec, "aac") ? AIR_CODEC_AAC : AIR_CODEC_ALAC,
        .rate = f->sample_rate == 44100 ? AUDIO_RATE_44K1 : AUDIO_RATE_48K, .bits = (uint32_t)f->bits_per_sample, .frames = (uint32_t)f->frame_size,
    };
    LOCK();
    drop_pcm();
    set_format(&fmt);
    UNLOCK();
}

void sound_engine_set_encryption(const sound_cipher_t *c)
{
    xSemaphoreTake(s.work, portMAX_DELAY);
    s.encrypted = c->type != SOUND_CIPHER_NONE;
    memcpy(s.key, c->key, sizeof(s.key));
    xSemaphoreGive(s.work);
}

static void begin(void)
{
    LOCK();
    drop_pcm();
    air_flush_reset(&s.flush);
    s.playing = false;
    s.anchor.valid = false;
    s.latency = 0;
    s.gated = false;
    s.client_ip = 0;
    memset(&s.client_control, 0, sizeof(s.client_control));
    UNLOCK();
    _Atomic uint32_t *const counters[] = { &s_packets, &s_late, &s_bad, &s_gaps, &s_resyncs };
    for (size_t i = 0; i < sizeof(counters) / sizeof(counters[0]); i++) {
        atomic_store(counters[i], 0U);
    }
    buffered_reset();
    xSemaphoreTake(s.stopped, 0);
    s.run = true;
    xTaskNotifyGive(s.rx_task);
}

esp_err_t sound_engine_start_stream(uint16_t data_port, uint16_t control_port, uint16_t tcp_port)
{
    (void)tcp_port;
    sound_engine_stop();
    s.data_fd = socket_utils_bind_udp(data_port, 0, 65536, NULL);
    s.control_fd = socket_utils_bind_udp(control_port, 0, 16384, NULL);
    if (s.data_fd < 0 || s.control_fd < 0) {
        if (s.data_fd >= 0) close(s.data_fd);
        if (s.control_fd >= 0) close(s.control_fd);
        s.data_fd = s.control_fd = -1;
        return ESP_FAIL;
    }
    begin();
    return ESP_OK;
}

esp_err_t sound_engine_start_buffered(uint16_t tcp_port)
{
    sound_engine_stop();
    s.listen_fd = socket_utils_bind_tcp_listener(tcp_port, 1, false, &s.port);
    if (s.listen_fd < 0) {
        return ESP_FAIL;
    }
    begin();
    return ESP_OK;
}

uint16_t sound_engine_get_buffered_port(void) { return s.port; }

void sound_engine_stop(void)
{
    if (s.run) {
        s.run = false;
        if (xSemaphoreTake(s.stopped, pdMS_TO_TICKS(2000)) != pdTRUE) {
            ESP_LOGE(TAG, "receiver did not stop");
        }
    }
    LOCK();
    s.playing = false;
    s.anchor.valid = false;
    drop_pcm();
    UNLOCK();
}

void sound_engine_set_client_control(uint32_t client_ip, uint16_t port)
{
    LOCK();
    s.client_ip = client_ip;
    s.client_control = (struct sockaddr_in){ .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = client_ip };
    UNLOCK();
}

void sound_engine_set_playout_latency_samples(uint32_t n)
{
    LOCK();
    s.latency = n;
    UNLOCK();
}

void sound_engine_set_playing(bool playing)
{
    if (!playing) {
        sound_engine_pause();
        return;
    }
    LOCK();
    if (!s.playing) {
        s.playing = true;
        // 由暫停恢復：指定位置之前的內容已經播過，等時間到之前保持靜音。即時串流的 anchor 是持續更新的對照，不設限
        s.gated = s.type == SOUND_STREAM_BUFFERED && s.anchor.valid;
        s.gate = s.anchor.rtp;
    }
    UNLOCK();
}

void sound_engine_pause(void)
{
    LOCK();
    s.playing = false;
    if (s.type == SOUND_STREAM_BUFFERED) {
        s.anchor.valid = false;         // 恢復播放時會收到新的對照；已解碼的內容保留
    }
    UNLOCK();
}

void sound_engine_set_anchor_time(uint64_t clock_id, uint64_t network_time_ns, uint32_t rtp_time)
{
    LOCK();
    s.anchor = (air_anchor_t){ .valid = network_time_ns <= INT64_MAX && clock_id != 0U, .clock_id = clock_id,
                               .apple_ns = (int64_t)network_time_ns, .rtp = rtp_time };
    UNLOCK();
}

void sound_engine_set_immediate_flush(uint32_t until_seq, uint32_t until_ts)
{
    (void)until_ts;
    LOCK();
    s.playing = false;
    s.anchor.valid = false;
    drop_pcm();
    air_flush_now(&s.flush, until_seq);
    UNLOCK();
    xTaskNotifyGive(s.decode_task);
}

esp_err_t sound_engine_set_deferred_flush_range(uint32_t from_seq, uint32_t from_ts, uint32_t until_seq, uint32_t until_ts, bool timestamps_valid)
{
    (void)from_ts; (void)until_ts; (void)timestamps_valid;
    LOCK();
    const bool ok = air_flush_later(&s.flush, from_seq, until_seq);
    UNLOCK();
    return ok ? ESP_OK : ESP_ERR_NO_MEM;
}

void sound_engine_realtime_flush_to_rtp(uint32_t rtp)
{
    LOCK();
    s.gated = true;                     // 之前的內容靜音，時間對照維持不變
    s.gate = rtp;
    UNLOCK();
}
