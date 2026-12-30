// 收訊引擎的電腦端測試：真正的 sound_engine.c + 模擬傳送端 (TCP / UDP 本機連線)。
// 封包內容為未壓縮的 PCM，樣本值由時間戳推得，因此可以逐一確認「此刻播出的是不是該時間戳的聲音」。
// 於 p4_local_dac 目錄執行：
//   cc -std=gnu11 -O1 -Itest_host/airplay/fake -Imain -Imain/airplay -Icomponents/{ap2_core,apple_clock,helpers}/include test_host/airplay/test_engine.c main/airplay/{sound_engine,air_rules,pcm_store}.c -o /tmp/engine && /tmp/engine
#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>
#include "air_decode.h"
#include "ap2_audio_crypto.h"
#include "app_config.h"
#include "apple_clock.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "socket_utils.h"
#include "sound_engine.h"

static int s_ok, s_bad;
#define CHECK(c) do { if (c) s_ok++; else { s_bad++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

_Thread_local TaskHandle_t fake_self;

// --- 模擬的系統功能 ---
#define APPLE_OFFSET_NS 777000000000LL          // Apple 時鐘與本機相差 777 秒，且快 30 ppm
#define GM 0x1122334455667788ULL
static int64_t s_epoch;
static bool    s_clock_on = true;
static _Thread_local int64_t s_seen;            // 本執行緒最近一次讀到的時間：引擎取聲音時依據的時刻

int64_t esp_timer_get_time(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    s_seen = (int64_t)t.tv_sec * 1000000LL + t.tv_nsec / 1000 - s_epoch;
    return s_seen;
}

int64_t apple_clock_at(const apple_clock_line_t *l, int64_t local_ns)
{
    const int64_t dt = local_ns - l->base_local_ns;
    return l->base_apple_ns + dt + (int64_t)((double)dt * l->rate_ppb / 1e9);
}

void apple_clock_get(apple_clock_line_t *l)
{
    *l = (apple_clock_line_t){ .ready = s_clock_on, .grandmaster_clock_id = GM, .base_apple_ns = APPLE_OFFSET_NS, .rate_ppb = 30000 };
}

static int64_t apple_time(int64_t us) { apple_clock_line_t l; apple_clock_get(&l); return apple_clock_at(&l, us * 1000LL); }
static int64_t apple_now(void) { return apple_time(esp_timer_get_time()); }

int ap2_audio_decrypt_buffered(const uint8_t *key, const uint8_t *p, size_t len, uint8_t *out, size_t cap)
{
    if (key == NULL || key[0] != 0x42 || len < 12U + 1U || len - 13U > cap || p[len - 1U] != 0x5A) return -1;     // 最後一個位元組代替驗證碼
    memcpy(out, p + 12, len - 13U);
    return (int)(len - 13U);
}

int ap2_audio_decrypt_rtp(const uint8_t *key, const uint8_t *in, size_t in_len, uint8_t *out, size_t cap, const uint8_t *p, size_t len)
{
    (void)in; (void)in_len;
    return ap2_audio_decrypt_buffered(key, p, len, out, cap);
}

static uint32_t s_resets;
void air_decoder_close(air_decoder_t *d) { (void)d; }
void air_decoder_reset(air_decoder_t *d) { (void)d; s_resets++; }
uint32_t air_decoder_run(air_decoder_t *d, const air_format_t *f, uint8_t *au, uint32_t len, uint8_t *pcm, uint32_t cap)
{
    if (len == 0 || len % 4U || len > cap) return 0;
    d->bits = 16;
    d->channels = 2;
    d->fmt = *f;
    memcpy(pcm, au, len);
    return len / 4U;
}

static int bind_any(int type, uint16_t port, uint16_t *bound)
{
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t n = sizeof(a);
    const int fd = socket(AF_INET, type, 0);
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0) { close(fd); return -1; }
    getsockname(fd, (struct sockaddr *)&a, &n);
    if (bound) *bound = ntohs(a.sin_port);
    return fd;
}

int socket_utils_bind_udp(uint16_t port, int t, int b, uint16_t *bound) { (void)t; (void)b; return bind_any(SOCK_DGRAM, port, bound); }
int socket_utils_bind_tcp_listener(uint16_t port, int backlog, bool nb, uint16_t *bound)
{
    (void)nb;
    const int fd = bind_any(SOCK_STREAM, port, bound);
    if (fd >= 0) listen(fd, backlog);
    return fd;
}
void sound_engine_set_volume_q15(int32_t q) { (void)q; }

// --- 模擬傳送端 ---
static void be(uint8_t *p, uint64_t v, int n) { while (n--) { p[n] = (uint8_t)v; v >>= 8; } }
static int16_t tone(uint32_t rtp) { return (int16_t)(1000 + rtp % 16384U); }       // 每個時間戳的樣本值，永遠不為零；週期為 2 的冪次，跨越 32 位元邊界時仍連續

static uint32_t body(uint8_t *p, uint32_t rtp, uint32_t frames)
{
    for (uint32_t i = 0; i < frames; i++) {
        const int16_t v = tone(rtp + i), w = (int16_t)-v;
        memcpy(p + 4U * i, &v, 2);
        memcpy(p + 4U * i + 2U, &w, 2);
    }
    p[4U * frames] = 0x5A;
    return 4U * frames + 1U;
}

static void send_buffered(int fd, uint32_t seq, uint32_t rtp, uint32_t ssrc, uint32_t frames, bool damaged)
{
    uint8_t p[8192];
    const uint32_t n = 14U + body(p + 14, rtp, frames);
    be(p, n, 2);
    be(p + 2, 0x80800000U | seq, 4);
    be(p + 6, rtp, 4);
    be(p + 10, ssrc, 4);
    if (damaged) p[n - 1U] = 0;
    for (uint32_t off = 0; off < n;) {
        const ssize_t m = send(fd, p + off, n - off, 0);
        if (m <= 0) return;
        off += (uint32_t)m;
    }
}

static int tcp_connect(uint16_t port)
{
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0);
    return fd;
}

// --- 模擬播放端：如 air_source.c 每毫秒取一次，記錄每一幀與它「應該出聲」的時刻 ---
#define OUT_FRAMES (384U + 64U + 512U + 80U)
static struct { int32_t v; int64_t apple_ns; } s_log[48000 * 12];
static uint32_t s_n;
static bool     s_active;

static void play(uint32_t ms)
{
    const int64_t end = esp_timer_get_time() + (int64_t)ms * 1000;
    while (esp_timer_get_time() < end) {
        static int32_t b[64][2];
        const uint32_t start = s_n;
        for (int k = 0; k < 200; k++) {
            const uint32_t n = sound_engine_pull(b, 64, &s_active);
            for (uint32_t i = 0; i < n && s_n < sizeof(s_log) / sizeof(s_log[0]); i++) {
                s_log[s_n++].v = b[i][0];
                CHECK(b[i][1] <= 0);
            }
            if (n == 0U) break;
        }
        const uint32_t rate = sound_engine_rate();
        const int64_t t = apple_time(s_seen) + (int64_t)OUT_FRAMES * 1000000000LL / rate;
        for (uint32_t i = start; i < s_n; i++) {
            s_log[i].apple_ns = t - (int64_t)(s_n - 1U - i) * 1000000000LL / rate;
        }
        usleep(1000);
    }
}

// 逐幀比對：聲音是否等於該時刻應有的時間戳。回傳最大時間誤差 (毫秒)；*good = 正確的幀數，*silent = 無聲的幀數
static double verify(uint32_t from, const air_anchor_t *a, uint32_t rate, uint32_t latency, uint32_t *good, uint32_t *silent)
{
    double worst = 0.0;
    uint32_t run = 0;
    int32_t prev = 0;
    *good = *silent = 0;
    for (uint32_t i = from; i < s_n; i++) {
        uint32_t want;
        air_target_rtp(a, s_log[i].apple_ns, rate, latency, &want);
        const int32_t v = s_log[i].v >> 16;
        const bool next = v == prev + 1 || (v == 1000 && prev == 17383);    // 正常播放時逐幀加一；淡入、淡出與靜音則否
        prev = v;
        if (!next) { run = 0; (*silent)++; continue; }
        if (++run <= 2U) continue;
        const int32_t d = (int32_t)(((uint32_t)(v - 1000) - want + 8192U) % 16384U) - 8192;
        const double ms = 1000.0 * (d < 0 ? -d : d) / rate;
        if (ms > 2.5 && worst <= 2.5) printf("  frame %u of %u: value %d, expected timestamp %u (off by %d)\n", i - from, s_n - from, (int)v, want, (int)d);
        worst = ms > worst ? ms : worst;
        (*good)++;
    }
    return worst;
}

static sound_cipher_t s_key = { .type = SOUND_CIPHER_CHACHA20_POLY1305, .key = { 0x42 }, .key_len = 32 };

static void setup(sound_stream_t type, int rate, int frames)
{
    sound_format_t f = { .codec = "ALAC", .sample_rate = rate, .channels = 2, .bits_per_sample = 16, .frame_size = frames };
    sound_engine_set_stream_type(type);
    sound_engine_set_format(&f);
    sound_engine_set_encryption(&s_key);
}

static air_anchor_t anchor_in(uint32_t rtp, int ms)
{
    const air_anchor_t a = { .valid = true, .clock_id = GM, .apple_ns = apple_now() + (int64_t)ms * 1000000LL, .rtp = rtp };
    sound_engine_set_anchor_time(a.clock_id, (uint64_t)a.apple_ns, a.rtp);
    sound_engine_set_playing(true);
    return a;
}

#define F48 0x15000000U
#define F44 0x0000FACEU

static void test_buffered(void)
{
    uint32_t good, silent, seq = 0x7FFFF0U, rtp = 0xFFFFF000U;     // 序號與時間戳都跨越邊界
    sound_stats_t st;
    setup(SOUND_STREAM_BUFFERED, 48000, 352);
    CHECK(sound_engine_start_buffered(0) == ESP_OK);
    int fd = tcp_connect(sound_engine_get_buffered_port());
    for (int i = 0; i < 2000; i++, seq = (seq + 1U) & 0x7FFFFFU, rtp += 352) {
        if (i == 300) continue;                                     // 缺一個封包
        send_buffered(fd, seq, rtp, F48, 352, i == 200);            // 一個驗證失敗的封包
    }
    s_n = 0;
    play(100);
    CHECK(s_n == 0 && !s_active);                                   // 沒有開始指令就不出聲
    sound_engine_get_stats(&st);
    CHECK(st.pcm_ms > 1900.0f && st.pcm_ms < 2100.0f && st.fifo_kb > 1000U);        // 先解碼 2 秒，其餘留在 FIFO

    const uint32_t r0 = 0xFFFFF000U;
    air_anchor_t a = anchor_in(r0, 200);
    play(3000);
    double ms = verify(0, &a, 48000, 0, &good, &silent);
    printf("buffered: %u frames, worst timing error %.2f ms, %u silent\n", good, ms, silent);
    CHECK(good > 48000U * 26U / 10U && ms < 2.5 && silent < 48000U * 3U / 10U);
    sound_engine_get_stats(&st);
    CHECK(st.bad == 1 && st.gaps == 704U && st.resyncs == 0 && s_resets >= 1U);     // 兩個壞封包各 352 幀靜音，不影響其他部分

    // 暫停再繼續：從暫停處接續，不重播也不跳過
    const uint32_t before = s_n;
    uint32_t at;
    air_target_rtp(&a, apple_now(), 48000, 0, &at);
    sound_engine_pause();
    play(300);
    CHECK(!s_active && s_n - before <= 512U);                       // 尾音後停止送資料
    const uint32_t mark = s_n;
    a = anchor_in(at, 150);
    play(1000);
    ms = verify(mark, &a, 48000, 0, &good, &silent);
    uint32_t first = mark;
    while (first < s_n && (s_log[first].v >> 16) < 100) first++;
    air_target_rtp(&a, s_log[first].apple_ns, 48000, 0, &good);
    printf("resume: worst %.2f ms, starts %d frames after the paused position\n", ms, (int)(good - at));
    CHECK(ms < 2.5 && (int32_t)(good - at) >= -120 && (int32_t)(good - at) < 200);

    // 換歌：立即清除，未到 until 的封包全部丟棄，新內容使用全新的時間戳
    sound_engine_set_immediate_flush(0x20000U, 0);
    CHECK((play(50), !s_active));
    seq = 0x20000U;
    rtp = 5000000U;
    for (int i = 0; i < 600; i++, seq++, rtp += 352) send_buffered(fd, seq, rtp, F48, 352, false);
    usleep(200000);
    const uint32_t mark2 = s_n;
    a = anchor_in(5000000U, 100);
    play(1000);
    ms = verify(mark2, &a, 48000, 0, &good, &silent);
    printf("new track: %u frames, worst %.2f ms\n", good, ms);
    CHECK(good > 40000U && ms < 2.5);

    // 48 kHz 播完後接 44.1 kHz (混合取樣率的播放清單)
    uint32_t rtp2 = 9000000U;
    for (int i = 0; i < 400; i++, seq++, rtp2 += 352) send_buffered(fd, seq, rtp2, F44, 352, false);
    const int64_t end = a.apple_ns + (int64_t)(rtp - 5000000U) * 1000000000LL / 48000;
    const int64_t wait = (end - apple_now()) / 1000000;
    play((uint32_t)wait + 100U);
    CHECK(sound_engine_rate() == 44100U);
    const uint32_t mark3 = s_n;
    play(1000);
    const air_anchor_t b = { .valid = true, .clock_id = GM, .apple_ns = end, .rtp = 9000000U };
    ms = verify(mark3, &b, 44100, 0, &good, &silent);
    printf("rate change: %u frames at 44.1 kHz, worst %.2f ms\n", good, ms);
    CHECK(good > 40000U && ms < 2.5);

    // 長度欄位損壞：斷線，重新連線後可繼續
    const uint8_t junk[4] = { 0xFF, 0xFF, 0, 0 };
    send(fd, junk, sizeof(junk), 0);
    play(1500);
    char c;
    CHECK(recv(fd, &c, 1, 0) <= 0);
    close(fd);
    fd = tcp_connect(sound_engine_get_buffered_port());
    usleep(200000);
    sound_engine_set_immediate_flush(0, 0);
    for (int i = 0; i < 300; i++) send_buffered(fd, (uint32_t)i, 352U * (uint32_t)i, F48, 352, false);
    usleep(200000);
    const uint32_t mark4 = s_n;
    a = anchor_in(0, 50);
    play(500);
    ms = verify(mark4, &a, 48000, 0, &good, &silent);
    CHECK(good > 20000U && ms < 2.5);

    // 沒有時鐘時沿用最後的對照，聲音不中斷
    s_clock_on = false;
    const uint32_t mark5 = s_n;
    play(300);
    verify(mark5, &a, 48000, 0, &good, &silent);
    CHECK(good > 13000U && silent <= 1U);
    s_clock_on = true;
    close(fd);
    sound_engine_stop();
    s_n = 0;
    play(50);
    CHECK(!s_active);
}

static void test_realtime(void)
{
    uint16_t data_port, control_port, my_port;
    uint32_t good, silent;
    sound_stats_t st;
    close(bind_any(SOCK_DGRAM, 0, &data_port));
    close(bind_any(SOCK_DGRAM, 0, &control_port));
    const int fd = bind_any(SOCK_DGRAM, 0, &my_port);
    setup(SOUND_STREAM_REALTIME, 44100, 352);
    CHECK(sound_engine_start_stream(data_port, control_port, 0) == ESP_OK);
    sound_engine_set_playout_latency_samples(11025);
    sound_engine_set_client_control(htonl(INADDR_LOOPBACK), my_port);
    sound_engine_set_playing(true);
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(data_port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) }, ctl = to;
    ctl.sin_port = htons(control_port);

    // 傳送端以實際速度送出，比播放時間早 1 秒；丟掉 5%，另有 5% 順序對調
    const uint32_t r0 = 123456U;
    const air_anchor_t a = { .valid = true, .clock_id = GM, .apple_ns = apple_now(), .rtp = r0 };
    uint32_t sent = 0, resent = 0, refused = 0;
    static bool asked[700];
    s_n = 0;
    srand(5);
    while (sent < 700U) {
        uint32_t due;
        air_target_rtp(&a, apple_now() + 750000000LL, 44100, 0, &due);
        while (sent < 700U && (int32_t)(due - (r0 + sent * 352U)) >= 0) {
            const uint32_t order[2] = { sent + 1U, sent };
            const bool swap = sent % 20U == 6U;
            for (uint32_t k = 0; k < (swap ? 2U : 1U); k++, sent++) {
                uint8_t p[2048] = { 0x80, 0x60 };
                const uint32_t i = swap ? order[k] : sent;
                be(p + 2, 65500U + i, 2);
                be(p + 4, r0 + i * 352U, 4);
                const uint32_t n = 12U + body(p + 12, r0 + i * 352U, 352);
                if (i % 20U != 13U || i == 0U) sendto(fd, p, n, 0, (struct sockaddr *)&to, sizeof(to));
            }
        }
        uint8_t d[28] = { 0x80, 0xD7 };
        be(d + 4, a.rtp, 4);
        be(d + 8, (uint64_t)a.apple_ns, 8);
        be(d + 20, GM, 8);
        sendto(fd, d, sizeof(d), 0, (struct sockaddr *)&ctl, sizeof(ctl));
        uint8_t q[64];
        while (recv(fd, q, sizeof(q), MSG_DONTWAIT) == 8) {         // 回應補送要求，其中一部分裝作沒收到
            for (uint32_t k = 0; k < air_be16(q + 6); k++) {
                const uint16_t s16 = (uint16_t)(air_be16(q + 4) + k);
                const uint32_t i = (uint16_t)(s16 - 65500U);
                if (i >= 700U) continue;
                if (i > 100U && i < 220U && !asked[i]) { asked[i] = true; refused++; continue; }
                uint8_t p[2048] = { 0x80, 0xD6, 0, 1, 0x80, 0x60 };
                be(p + 6, s16, 2);
                be(p + 8, r0 + i * 352U, 4);
                const uint32_t n = 16U + body(p + 16, r0 + i * 352U, 352);
                sendto(fd, p, n, 0, (struct sockaddr *)&ctl, sizeof(ctl));
                resent++;
            }
        }
        play(5);
    }
    sound_engine_get_stats(&st);
    const double ms = verify(0, &a, 44100, 11025, &good, &silent);
    printf("realtime: %u frames, worst %.2f ms, lost %u recovered %u resent %u, gaps %u, late %u\n", good, ms, st.lost, st.recovered, resent, st.gaps, st.late);
    CHECK(good > 44100U * 4U && ms < 2.5 && st.gaps == 0U && refused == 6U && resent >= 30U && st.recovered + 1U >= st.lost && st.bad == 0U);     // 最後一個遺失的來不及要求
    close(fd);
    sound_engine_stop();
}

int main(void)
{
    s_epoch = 0;
    s_epoch = esp_timer_get_time() - 5000000;
    CHECK(sound_engine_init() == ESP_OK);
    test_buffered();
    test_realtime();
    sound_engine_set_stream_type(SOUND_STREAM_BUFFERED);            // 開始後立刻停止，重複多次
    for (int i = 0; i < 20; i++) {
        CHECK(sound_engine_start_buffered(0) == ESP_OK);
        sound_engine_stop();
    }
    printf("%d ok, %d failed\n", s_ok, s_bad);
    return s_bad != 0;
}
