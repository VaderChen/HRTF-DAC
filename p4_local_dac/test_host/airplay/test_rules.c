// AirPlay 收訊規則的電腦端測試。於 p4_local_dac 目錄執行：
//   cc -std=c11 -Imain -Imain/airplay -Icomponents/wifi test_host/airplay/test_rules.c main/airplay/{air_rules,pcm_store}.c components/wifi/portal_text.c -o /tmp/rules && /tmp/rules
#include <stdio.h>
#include <stdlib.h>
#include "air_rules.h"
#include "byte_fifo.h"
#include "pcm_store.h"
#include "portal_text.h"

static int s_ok, s_bad;
#define CHECK(c) do { if (c) s_ok++; else { s_bad++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

#define CAP 4096U
static int32_t s_mem[CAP][2];

static uint32_t put(pcm_store_t *s, uint32_t rtp, uint32_t n)       // 樣本值 = 時間戳低 15 位元
{
    uint8_t b[1024 * 4];
    for (uint32_t i = 0; i < n; i++) {
        const uint16_t l = (uint16_t)((rtp + i) & 0x7FFF), r = (uint16_t)-(int)l;
        b[4 * i] = (uint8_t)l; b[4 * i + 1] = (uint8_t)(l >> 8);
        b[4 * i + 2] = (uint8_t)r; b[4 * i + 3] = (uint8_t)(r >> 8);
    }
    return pcm_store_write(s, rtp, b, n, 2, 2);
}

static bool is(const pcm_store_t *s, uint32_t rtp)
{
    int32_t v[2];
    const int32_t l = (int32_t)(rtp & 0x7FFF);
    return pcm_store_get(s, rtp, v) && (v[0] >> 16) == l && (v[1] >> 16) == -l;
}

static bool none(const pcm_store_t *s, uint32_t rtp) { int32_t v[2]; return !pcm_store_get(s, rtp, v); }

static void test_store(void)
{
    pcm_store_t s;
    memset(s_mem, 0xFF, sizeof(s_mem));                 // 開機時記憶體是亂數
    pcm_store_init(&s, s_mem, CAP);
    CHECK(none(&s, 0) && none(&s, 1234));

    const uint32_t t0 = 0xFFFFFE00U;                    // 時間戳跨越 32 位元邊界
    CHECK(put(&s, t0, 352) == 352 && put(&s, t0 + 704, 352) == 352);
    CHECK(is(&s, t0) && is(&s, t0 + 351) && none(&s, t0 + 352) && is(&s, t0 + 704));
    CHECK(put(&s, t0 + 352, 352) == 352 && is(&s, t0 + 352) && is(&s, t0 + 703));   // 遲到的封包補上空格
    CHECK(s.end == t0 + 1056U);

    CHECK(put(&s, t0 + CAP - 100, 352) == 100);         // 超出視窗的部分不存
    CHECK(put(&s, t0 - 352, 352) == 0);                 // 視窗之前的不存
    pcm_store_set_base(&s, t0 + 1000);
    CHECK(none(&s, t0 + 999) && is(&s, t0 + 1000) && none(&s, t0 + CAP + 999));     // 同一格不會讀到上一輪的資料
    pcm_store_set_base(&s, t0 + 500);                   // 往回
    CHECK(none(&s, t0 + 999) && is(&s, t0 + 1000) && none(&s, t0 + CAP + 400));
    pcm_store_set_base(&s, t0 + 100000);                // 跳很遠：全部清空
    CHECK(none(&s, t0 + 100000) && s.empty);

    // 與簡單模型比對：隨機寫入、隨機移動視窗
    static uint8_t model[1U << 16];
    pcm_store_reset(&s);
    memset(model, 0, sizeof(model));
    srand(7);
    uint32_t base = 30000;
    put(&s, base, 1);
    model[base] = 1;
    bool same = true;
    for (int k = 0; k < 4000 && same; k++) {
        if (rand() % 3) {
            const uint32_t at = base + (uint32_t)(rand() % 6000) - 1000U, n = 1U + (uint32_t)rand() % 1000U;
            put(&s, at, n);
            for (uint32_t i = 0; i < n; i++) if (at + i - base < CAP) model[at + i] = 1;
        } else {
            uint32_t nb = base + (uint32_t)(rand() % 1200) - 500U;
            if (nb < 8000U || nb > 50000U) nb = base;
            pcm_store_set_base(&s, nb);
            base = nb;
            for (uint32_t i = 0; i < sizeof(model); i++) if (i - base >= CAP) model[i] = 0;
        }
        for (uint32_t i = base - 50U; i < base + CAP + 50U; i++) same = same && (model[i] ? is(&s, i) : none(&s, i));
    }
    CHECK(same);

    const uint8_t b24[6] = { 0x01, 0x02, 0x83, 0xFF, 0xFF, 0x7F };
    int32_t v[2];
    pcm_store_reset(&s);
    pcm_store_write(&s, 5, b24, 1, 3, 2);
    CHECK(pcm_store_get(&s, 5, v) && v[0] == (int32_t)0x83020101 && v[1] == 0x7FFFFF00);
    pcm_store_write(&s, 6, b24, 1, 3, 1);               // 單聲道複製到兩側
    CHECK(pcm_store_get(&s, 6, v) && (v[0] & ~1) == v[1]);
}

static void test_flush(void)
{
    air_flush_t f;
    air_flush_reset(&f);
    CHECK(!air_flush_drops(&f, 10));
    air_flush_now(&f, 100);
    CHECK(air_flush_drops(&f, 98) && air_flush_drops(&f, 99) && air_flush_drops(&f, 99) && !air_flush_drops(&f, 100) && !air_flush_drops(&f, 50));
    air_flush_now(&f, 0);
    CHECK(!air_flush_drops(&f, 5));
    air_flush_now(&f, 3);                               // 序號 23 位元，跨越邊界
    CHECK(air_flush_drops(&f, 0x7FFFFE) && air_flush_drops(&f, 0) && !air_flush_drops(&f, 3));

    CHECK(air_flush_later(&f, 200, 300) && air_flush_later(&f, 400, 402));
    CHECK(!air_flush_drops(&f, 199) && air_flush_drops(&f, 200) && air_flush_drops(&f, 200) && air_flush_drops(&f, 299) && !air_flush_drops(&f, 300));
    CHECK(!air_flush_drops(&f, 399) && air_flush_drops(&f, 400) && air_flush_drops(&f, 401) && !air_flush_drops(&f, 402));
    for (uint32_t i = 0; i < AIR_FLUSH_MAX; i++) CHECK(air_flush_later(&f, i, i + 1U));
    CHECK(!air_flush_later(&f, 99, 100));
    air_flush_now(&f, 2);                               // 立即清除會取消排定的清除
    CHECK(air_flush_drops(&f, 1) && !air_flush_drops(&f, 2) && !air_flush_drops(&f, 3));
}

static void test_rtx(void)
{
    static air_rtx_t r;
    uint16_t first = 0;
    air_rtx_reset(&r);
    air_rtx_received(&r, 65534, 0);
    air_rtx_received(&r, 2, 10);                        // 缺 65535, 0, 1 (跨越 16 位元邊界)
    CHECK(r.lost == 3 && air_rtx_due(&r, 65000, 50, &first) == 0);
    air_rtx_received(&r, 0, 60);                        // 只是順序對調
    CHECK(r.recovered == 1);
    CHECK(air_rtx_due(&r, 65000, 120, &first) == 1 && first == 65535);      // 不連續的分開要求
    CHECK(air_rtx_due(&r, 65000, 120, &first) == 1 && first == 1);
    CHECK(air_rtx_due(&r, 65000, 200, &first) == 0);
    CHECK(air_rtx_due(&r, 65000, 371, &first) == 1 && first == 65535);      // 沒補到就再要一次
    CHECK(air_rtx_due(&r, 1, 1000, &first) == 1 && first == 1);             // 65535 來不及播放，放棄
    CHECK(air_rtx_due(&r, 5, 9000, &first) == 0);
    air_rtx_received(&r, 200, 9000);
    CHECK(air_rtx_due(&r, 2, 9200, &first) == 64 && first == 3);            // 每次最多 64 個
    CHECK(air_rtx_due(&r, 2, 9200, &first) == 64 && first == 67);
    air_rtx_received(&r, 30000, 9300);                  // 中斷太久：重新開始，不要求補送
    CHECK(air_rtx_due(&r, 0, 99999, &first) == 0);
    uint8_t q[8];
    air_rtx_request(q, 0x0102, 0xABCD, 3);
    CHECK(q[0] == 0x80 && q[1] == 0xD5 && q[2] == 1 && q[3] == 2 && q[4] == 0xAB && q[5] == 0xCD && q[6] == 0 && q[7] == 3);
}

static void test_time(void)
{
    air_anchor_t a = { .valid = true, .clock_id = 1, .apple_ns = 5000000000LL, .rtp = 1000 };
    uint32_t t = 0;
    CHECK(air_target_rtp(&a, 6000000000LL, 44100, 0, &t) && t == 45100);
    CHECK(air_target_rtp(&a, 6000000000LL, 44100, 11025, &t) && t == 34075);
    CHECK(air_target_rtp(&a, 4500000000LL, 48000, 0, &t) && t == (uint32_t)(1000 - 24000));
    CHECK(air_target_rtp(&a, 5000000000LL + 36000LL * 1000000000LL, 48000, 0, &t) && t == 1000U + 1728000000U);     // 連續播放 10 小時
    CHECK(!air_target_rtp(&a, 5000000000LL + 90000LL * 1000000000LL, 48000, 0, &t));
    a.apple_ns = INT64_MAX;
    CHECK(!air_target_rtp(&a, 0, 48000, 0, &t));
    a.valid = false;
    CHECK(!air_target_rtp(&a, 0, 48000, 0, &t));
}

static void test_packets(void)
{
    uint8_t p[64] = { 0x80, 0xE0 };
    CHECK(air_rtp_payload(p, 64) == 12 && air_rtp_payload(p, 12) == 0 && air_rtp_payload(p, 5) == 0);
    p[0] = 0x92; p[20 + 3] = 2;                         // 兩個 CSRC 與 8 位元組擴充檔頭
    CHECK(air_rtp_payload(p, 64) == 32);
    p[20 + 2] = 0xFF; p[20 + 3] = 0xFF;                 // 宣稱的擴充長度超過封包
    CHECK(air_rtp_payload(p, 64) == 0 && air_rtp_payload(p, 21) == 0);
    p[1] = 0x54;
    CHECK(air_rtp_payload(p, 64) == 0);

    uint8_t d[28] = { 0x80, 0xD7, 0, 0, 0, 0, 1, 0 };
    d[15] = 9; d[27] = 7;
    air_anchor_t a = { 0 };
    CHECK(air_parse_anchor(d, 28, &a) && a.rtp == 256 && a.apple_ns == 9 && a.clock_id == 7 && a.valid);
    CHECK(!air_parse_anchor(d, 27, &a));

    const uint8_t h[12] = { 0x80, 0x80, 0, 5, 0, 0, 0, 6, 0x16, 0, 0, 0 };
    const air_header_t x = air_parse_header(h);
    air_format_t f;
    CHECK(x.seq == 5 && x.rtp == 6 && air_format_from_ssrc(x.ssrc, &f) && f.codec == AIR_CODEC_AAC && f.rate == 44100);
    CHECK(!air_format_from_ssrc(0x28000000U, &f));

    uint8_t s[7], c[24];
    air_adts_header(s, 48000, 1000);
    CHECK(s[0] == 0xFF && s[1] == 0xF1 && s[2] == 0x4C && s[3] == 0x80 && ((((uint32_t)s[3] & 3U) << 11) | ((uint32_t)s[4] << 3) | (s[5] >> 5)) == 1007U);
    CHECK(air_format_from_ssrc(0x15000000U, &f));
    air_alac_cookie(c, &f);
    CHECK(air_be32(c) == 352 && c[5] == 24 && c[9] == 2 && air_be32(c + 20) == 48000);
}

static void test_fifo(void)
{
    static uint8_t mem[256];
    byte_fifo_t f = { .mem = mem, .cap = sizeof(mem) };
    uint32_t in = 0, out = 0;
    bool same = true;
    srand(3);
    for (int k = 0; k < 20000; k++) {
        uint32_t n;
        uint8_t *w = byte_fifo_space(&f, &n), b[100];
        n = n ? (uint32_t)rand() % (n + 1U) : 0U;
        for (uint32_t i = 0; i < n; i++) w[i] = (uint8_t)(in++ * 31U);
        byte_fifo_commit(&f, n);
        const uint32_t m = (uint32_t)rand() % sizeof(b);
        if (byte_fifo_level(&f) >= m) {
            byte_fifo_peek(&f, 0, b, m);
            for (uint32_t i = 0; i < m; i++) same = same && b[i] == (uint8_t)(out++ * 31U);
            byte_fifo_skip(&f, m);
        }
    }
    CHECK(same && in > 100000U);
}

static void test_portal(void)
{
    char o[33], e[40];
    CHECK(portal_form_get("ssid=My+Home&other=&pass=a%26b%3D%25", "ssid", o, sizeof(o)) && strcmp(o, "My Home") == 0);
    CHECK(portal_form_get("ssid=My+Home&other=&pass=a%26b%3D%25", "pass", o, sizeof(o)) && strcmp(o, "a&b=%") == 0);
    CHECK(portal_form_get("ssid=x&other=", "other", o, sizeof(o)) && o[0] == '\0');
    CHECK(portal_form_get("ssid=%E5%AE%B6", "ssid", o, sizeof(o)) && strcmp(o, "家") == 0);
    CHECK(!portal_form_get("xssid=1&pass=2", "ssid", o, sizeof(o)) && !portal_form_get("", "ssid", o, sizeof(o)));
    CHECK(!portal_form_get("ssid=%4", "ssid", o, sizeof(o)) && !portal_form_get("ssid=%", "ssid", o, sizeof(o)) && !portal_form_get("ssid=a%00b", "ssid", o, sizeof(o)));
    CHECK(!portal_form_get("ssid=0123456789012345678901234567890123", "ssid", o, sizeof(o)));
    portal_html_escape("<b>\"&'", e, sizeof(e));
    CHECK(strcmp(e, "&lt;b&gt;&quot;&amp;&#39;") == 0);
    portal_html_escape("aa<<<<<<<<<<<<", e, 12);
    CHECK(strcmp(e, "aa&lt;&lt;") == 0);
    CHECK(portal_wifi_valid("a", "") && portal_wifi_valid("a", "12345678") && !portal_wifi_valid("a", "1234567") && !portal_wifi_valid("", "12345678"));
    CHECK(!portal_wifi_valid("a", "0123456789012345678901234567890123456789012345678901234567890zzz"));
}

int main(void)
{
    test_portal();
    test_store();
    test_flush();
    test_rtx();
    test_time();
    test_packets();
    test_fifo();
    printf("%d ok, %d failed\n", s_ok, s_bad);
    return s_bad != 0;
}
