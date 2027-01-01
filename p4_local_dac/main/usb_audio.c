#include "usb_audio.h"

#include <math.h>
#include "esp_check.h"
#include "esp_log.h"
#include "esp_private/usb_phy.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/usb_dwc_struct.h"
#include "tusb.h"
#include "audio_input.h"
#include "hrtf_engine.h"
#include "rate_conv.h"

static const char *TAG = "usb";

#define VOL_MIN_256 (-60 * 256)
#define VOL_MAX_256 0
#define VOL_RES_256 64              // 0.25 dB：滑桿每 1% 都有對應的值

#define EP_AUDIO_OUT_INDEX 0        // 暫存器 out_eps[] 從端點 1 開始；音訊為端點 1 (usb_descriptors.c)
#define RECONNECT_US 800000         // 斷線時間需夠長，電腦才會視為新裝置並重新讀取聲道數

void usb_descriptors_set_layout(uint8_t layout, uint8_t sync);

static ring_t *s_ring;
static _Atomic uint8_t  s_layout;
static _Atomic uint8_t  s_sync, s_want_sync;        // usb_sync_t
static _Atomic bool     s_switching;
static _Atomic uint32_t s_rate = AUDIO_RATE_DEFAULT;
static _Atomic bool     s_streaming, s_enabled = true;
static _Atomic uint32_t s_packets, s_bad;
static int16_t s_vol_256 = -20 * 256;      // 電腦與板子共用同一個音量。連線後由電腦設定；電腦第一次見到這個格式時會讀取此值，因此不從最大聲開始
static bool    s_mute;

#define NOTIFY_VOLUME 1U
#define NOTIFY_MUTE   2U
static _Atomic uint32_t s_notify;   // 尚未通知電腦的項目
static _Atomic uint32_t s_vol_sent, s_vol_read;

static _Atomic bool s_key_up;       // 媒體鍵已按下，放開的訊息還沒送出

// 媒體鍵：先送「按下」，電腦收到後再送「放開」。只送出按鍵，由電腦決定控制哪個播放程式
static void release_key(void)
{
    const uint8_t up = 0;
    atomic_store(&s_key_up, !tud_hid_report(0, &up, sizeof(up)));
}

void tud_hid_report_complete_cb(uint8_t instance, uint8_t const *report, uint16_t len)
{
    (void)instance;
    if (len > 0U && report[0] != 0U) {
        release_key();
    }
}

void tud_hid_report_failed_cb(uint8_t instance, hid_report_type_t type, uint8_t const *report, uint16_t len)
{
    (void)instance; (void)report; (void)len;
    if (type == HID_REPORT_TYPE_INPUT) {
        atomic_store(&s_key_up, true);          // 不確定電腦是否收到，稍後補送「放開」
    }
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t id, hid_report_type_t type, uint8_t *buf, uint16_t len)
{
    (void)instance; (void)id;
    if (type != HID_REPORT_TYPE_INPUT || len == 0U) {
        return 0;
    }
    buf[0] = 0;
    return 1;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t id, hid_report_type_t type, uint8_t const *buf, uint16_t len)
{
    (void)instance; (void)id; (void)type; (void)buf; (void)len;
}

bool usb_audio_can_control(void)
{
    return !atomic_load(&s_switching) && tud_ready() && tud_speed_get() == TUSB_SPEED_HIGH;
}

void usb_audio_media_key(media_key_t key)
{
    if (key < MEDIA_KEYS && usb_audio_can_control() && !atomic_load(&s_key_up)) {
        const uint8_t down = (uint8_t)(1U << key);
        (void)tud_hid_report(0, &down, sizeof(down));       // 前一次還沒送完時略過
    }
}

// UAC2 中斷訊息：告訴電腦音量或靜音已改變，電腦會再讀取新的數值
static void notify_host(void)
{
    const uint32_t pending = atomic_load(&s_notify);
    if (pending == 0U || atomic_load(&s_switching) || !tud_mounted()) {
        return;
    }
    const uint32_t item = (pending & NOTIFY_MUTE) ? NOTIFY_MUTE : NOTIFY_VOLUME;
    const audio_interrupt_data_t msg = {
        .bInfo = 0, .bAttribute = AUDIO_CS_REQ_CUR,
        .wValue_cn_or_mcn = 0, .wValue_cs = (item == NOTIFY_MUTE) ? AUDIO_FU_CTRL_MUTE : AUDIO_FU_CTRL_VOLUME,
        .wIndex_ep_or_int = 0, .wIndex_entity_id = UAC_ENTITY_FEATURE,
    };
    atomic_fetch_and(&s_notify, ~item);         // 先清除，傳送期間的新變更才不會遺漏
    if (tud_audio_int_write(&msg)) {
        atomic_fetch_add(&s_vol_sent, 1);
    } else {
        atomic_fetch_or(&s_notify, item);       // 前一則尚未送完，稍後再試
    }
}

void tud_audio_int_xfer_cb(uint8_t rhport)
{
    (void)rhport;
    notify_host();
}

void usb_audio_set_volume(float db)
{
    int v = (int)lroundf(db * 256.0f / VOL_RES_256) * VOL_RES_256;
    v = v < VOL_MIN_256 ? VOL_MIN_256 : (v > VOL_MAX_256 ? VOL_MAX_256 : v);
    if (s_mute ? v == VOL_MIN_256 : v == s_vol_256) {
        return;
    }
    uint32_t item = NOTIFY_VOLUME;
    s_vol_256 = (int16_t)v;
    if (s_mute) {                               // 靜音時在板子上調音量：解除靜音並使用新音量
        s_mute = false;
        item |= NOTIFY_MUTE;
    }
    audio_input_apply_volume();
    atomic_fetch_or(&s_notify, item);
    notify_host();
}

// =============================================================================
// 收包時機診斷：分辨是主機沒有送，還是板子錯過
// =============================================================================
static usb_timing_t  s_timing;          // 只由 USB 中斷寫入
static _Atomic bool  s_timing_reset = true;

// 驅動收完一包才設定下一包，並指定只接收「設定當時的下一個微幀」的奇偶。
// 設定拖到下一個微幀才完成時，奇偶會和前一次相同，中間那一包就收不到 (late)。
// 設定及時，但該微幀結束時仍沒有封包，硬體會設定 incompip (empty)
static inline __attribute__((always_inline)) void note_timing(uint32_t frames)
{
    static uint32_t last, odd;
    static bool valid;
    const uint32_t now = USB_DWC_HS.dsts_reg.soffn;
    const uint32_t next_odd = USB_DWC_HS.out_eps[EP_AUDIO_OUT_INDEX].doepctl_reg.dpid;
    const bool empty = USB_DWC_HS.gintsts_reg.incompip;
    const usb_dwc_gintsts_reg_t clear = { .incompip = 1 };
    USB_DWC_HS.gintsts_reg.val = clear.val;     // 寫 1 清除；驅動沒有使用這個旗標
    if (atomic_exchange_explicit(&s_timing_reset, false, memory_order_relaxed)) {
        for (uint32_t i = 0; i <= USB_GAP_MAX; i++) s_timing.gap[i] = 0;
        for (uint32_t i = 0; i < 8U; i++) s_timing.phase[i] = 0;
        s_timing.late = s_timing.empty = s_timing.frames = 0;
        valid = false;
    }
    const uint32_t at = (now - ((now ^ odd) & 1U)) & 0x3FFFU;       // 這一包所在的微幀：奇偶必與前一次的設定相同
    if (valid) {
        const uint32_t gap = (at - last) & 0x3FFFU;
        s_timing.gap[gap < USB_GAP_MAX ? gap : USB_GAP_MAX]++;
        s_timing.phase[at & 7U]++;
        s_timing.late += next_odd == odd;
        s_timing.empty += empty;
        s_timing.frames += frames;
    }
    last = at;
    odd = next_odd;
    valid = true;
}

void usb_audio_get_timing(usb_timing_t *t) { *t = s_timing; }

// =============================================================================
// UAC2 控制請求
// =============================================================================
// rc_rates[] 由低到高：多聲道只提供前兩種 (44.1、48 kHz)，立體聲全部提供
static uint32_t rate_count(uint8_t layout) { return layout == HRTF_LAYOUT_STEREO ? RC_RATES : 2U; }

static bool rate_allowed(uint8_t layout, uint32_t fs) { return rc_rate_valid(fs) && fs <= rc_rates[rate_count(layout) - 1U]; }

bool tud_audio_get_req_entity_cb(uint8_t rhport, tusb_control_request_t const *p)
{
    const audio_control_request_t *req = (const audio_control_request_t *)p;

    if (req->bEntityID == UAC_ENTITY_CLOCK) {
        if (req->bControlSelector == AUDIO_CS_CTRL_SAM_FREQ && req->bRequest == AUDIO_CS_REQ_CUR) {
            audio_control_cur_4_t cur = { .bCur = (int32_t)atomic_load(&s_rate) };
            return tud_audio_buffer_and_schedule_control_xfer(rhport, p, &cur, sizeof(cur));
        }
        if (req->bControlSelector == AUDIO_CS_CTRL_SAM_FREQ && req->bRequest == AUDIO_CS_REQ_RANGE) {
            audio_control_range_4_n_t(RC_RATES) range;
            const uint32_t n = rate_count(atomic_load(&s_layout));
            range.wNumSubRanges = (uint16_t)n;
            for (uint32_t i = 0; i < n; i++) {
                range.subrange[i].bMin = range.subrange[i].bMax = (int32_t)rc_rates[i];
                range.subrange[i].bRes = 0;
            }
            return tud_audio_buffer_and_schedule_control_xfer(rhport, p, &range, (uint16_t)(2U + n * sizeof(range.subrange[0])));
        }
        if (req->bControlSelector == AUDIO_CS_CTRL_CLK_VALID && req->bRequest == AUDIO_CS_REQ_CUR) {
            audio_control_cur_1_t cur = { .bCur = 1 };
            return tud_audio_buffer_and_schedule_control_xfer(rhport, p, &cur, sizeof(cur));
        }
    } else if (req->bEntityID == UAC_ENTITY_FEATURE) {
        if (req->bControlSelector == AUDIO_FU_CTRL_MUTE && req->bRequest == AUDIO_CS_REQ_CUR) {
            audio_control_cur_1_t cur = { .bCur = s_mute };
            return tud_audio_buffer_and_schedule_control_xfer(rhport, p, &cur, sizeof(cur));
        }
        if (req->bControlSelector == AUDIO_FU_CTRL_VOLUME && req->bRequest == AUDIO_CS_REQ_CUR) {
            audio_control_cur_2_t cur = { .bCur = s_vol_256 };
            atomic_fetch_add(&s_vol_read, 1);
            return tud_audio_buffer_and_schedule_control_xfer(rhport, p, &cur, sizeof(cur));
        }
        if (req->bControlSelector == AUDIO_FU_CTRL_VOLUME && req->bRequest == AUDIO_CS_REQ_RANGE) {
            audio_control_range_2_n_t(1) range = {
                .wNumSubRanges = 1,
                .subrange = { { VOL_MIN_256, VOL_MAX_256, VOL_RES_256 } },
            };
            return tud_audio_buffer_and_schedule_control_xfer(rhport, p, &range, sizeof(range));
        }
    }
    return false;       // 不支援的請求回覆 STALL
}

bool tud_audio_set_req_entity_cb(uint8_t rhport, tusb_control_request_t const *p, uint8_t *buf)
{
    (void)rhport;
    const audio_control_request_t *req = (const audio_control_request_t *)p;
    if (req->bRequest != AUDIO_CS_REQ_CUR) {
        return false;
    }
    if (req->bEntityID == UAC_ENTITY_CLOCK && req->bControlSelector == AUDIO_CS_CTRL_SAM_FREQ && req->wLength == 4) {
        uint32_t fs;
        memcpy(&fs, buf, 4);
        if (!rate_allowed(atomic_load(&s_layout), fs)) {
            return false;
        }
        atomic_store(&s_rate, fs);          // DSP 任務於下一個區塊重設 I2S 與濾波器
        return true;
    }
    if (req->bEntityID == UAC_ENTITY_FEATURE && req->bControlSelector == AUDIO_FU_CTRL_MUTE && req->wLength == 1) {
        s_mute = buf[0] != 0;
        audio_input_apply_volume();
        return true;
    }
    if (req->bEntityID == UAC_ENTITY_FEATURE && req->bControlSelector == AUDIO_FU_CTRL_VOLUME && req->wLength == 2) {
        memcpy(&s_vol_256, buf, 2);
        audio_input_apply_volume();
        return true;
    }
    return false;
}

bool tud_audio_set_itf_cb(uint8_t rhport, tusb_control_request_t const *p)
{
    (void)rhport;
    atomic_store(&s_timing_reset, true);
    atomic_store(&s_streaming, tu_u16_low(p->wValue) != 0);
    return true;
}

bool tud_audio_set_itf_close_ep_cb(uint8_t rhport, tusb_control_request_t const *p)
{
    (void)rhport;
    (void)p;
    atomic_store(&s_streaming, false);
    return true;
}

// 每 125 us 一次：封包直接搬入環形緩衝區 (TinyUSB 0.19 的音訊 FIFO 沒有互斥鎖，可於 ISR 讀取)
bool IRAM_ATTR tud_audio_rx_done_isr(uint8_t rhport, uint16_t n_bytes, uint8_t func_id, uint8_t ep_out, uint8_t alt)
{
    (void)rhport;
    (void)func_id;
    (void)ep_out;
    (void)alt;
    // USB 順序 -> 內部順序 (FL FR FC LFE SL SR BL BR TFL TFR TBL TBR)
    static const DRAM_ATTR uint8_t map[HRTF_LAYOUT_USB_COUNT][UAC_MAX_CHANNELS] = {
        { AUDIO_CH_FL, AUDIO_CH_FR, AUDIO_CH_FC, AUDIO_CH_LFE, AUDIO_CH_SL, AUDIO_CH_SR },
        { AUDIO_CH_FL, AUDIO_CH_FR, AUDIO_CH_FC, AUDIO_CH_LFE, AUDIO_CH_BL, AUDIO_CH_BR, AUDIO_CH_SL, AUDIO_CH_SR },
        { AUDIO_CH_FL, AUDIO_CH_FR, AUDIO_CH_FC, AUDIO_CH_LFE, AUDIO_CH_BL, AUDIO_CH_BR, AUDIO_CH_SL, AUDIO_CH_SR,
          AUDIO_CH_TFL, AUDIO_CH_TFR, AUDIO_CH_TBL, AUDIO_CH_TBR },
        { AUDIO_CH_FL, AUDIO_CH_FR },
    };
    static const DRAM_ATTR uint8_t channels[HRTF_LAYOUT_USB_COUNT] = { 6, 8, 12, 2 };
    static int32_t buf[CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX / 4];
    static int32_t frames[CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX / 24 + 1][AUDIO_IN_CHANNELS];
    const uint8_t layout = atomic_load_explicit(&s_layout, memory_order_relaxed);
    const uint32_t ch = channels[layout], frame_bytes = ch * UAC_BYTES_PER_SAMPLE;

    note_timing(n_bytes / frame_bytes);
    atomic_fetch_add_explicit(&s_packets, 1U, memory_order_relaxed);
    if (!atomic_load_explicit(&s_enabled, memory_order_relaxed)) {
        tud_audio_clear_ep_out_ff();
        return true;
    }
    if (n_bytes % frame_bytes) {            // 封包不完整會造成聲道錯位，整包丟棄
        atomic_fetch_add_explicit(&s_bad, 1U, memory_order_relaxed);
        tud_audio_clear_ep_out_ff();
        return true;
    }
    const uint16_t chunk = (uint16_t)(sizeof(buf) / frame_bytes * frame_bytes);
    uint32_t got;
    while ((got = tud_audio_read(buf, chunk)) >= frame_bytes) {
        const uint32_t n = got / frame_bytes;
        const int32_t *src = buf;
        if (layout == HRTF_LAYOUT_STEREO) {
            ring_write(s_ring, buf, AUDIO_OUT_CHANNELS, n);
            continue;
        }
        for (uint32_t i = 0; i < n; i++) {
            for (uint32_t c = ch; c < AUDIO_IN_CHANNELS; c++) {     // 內部順序的前 ch 個必有資料
                frames[i][c] = 0;
            }
            for (uint32_t c = 0; c < ch; c++) {
                frames[i][map[layout][c]] = *src++;
            }
        }
        ring_write(s_ring, &frames[0][0], AUDIO_IN_CHANNELS, n);
    }
    return true;
}

// =============================================================================
void tud_mount_cb(void)
{
    ESP_LOGI(TAG, "mounted (%s)", tud_speed_get() == TUSB_SPEED_HIGH ? "High-Speed" : "Full-Speed: audio disabled");
}

void tud_umount_cb(void)
{
    atomic_store(&s_streaming, false);
    ESP_LOGI(TAG, "unmounted");
}

void tud_suspend_cb(bool remote_wakeup_en)
{
    (void)remote_wakeup_en;
    atomic_store(&s_streaming, false);
}

static void usb_task(void *arg)
{
    (void)arg;
    const usb_phy_config_t phy = {
        .controller = USB_PHY_CTRL_OTG,
        .target     = USB_PHY_TARGET_UTMI,
        .otg_mode   = USB_OTG_MODE_DEVICE,
        .otg_speed  = USB_PHY_SPEED_HIGH,
    };
    static usb_phy_handle_t handle;
    ESP_ERROR_CHECK(usb_new_phy(&phy, &handle));

    const tusb_rhport_init_t init = { .role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_HIGH };
    if (!tusb_init(1, &init)) {             // 中斷配置在本任務所在核心 (Core 0)
        ESP_LOGE(TAG, "TinyUSB init failed");
        vTaskDelete(NULL);
    }
    ESP_LOGI(TAG, "UAC2 %s ready on the High-Speed port", hrtf_layout_name(usb_audio_layout()));
    for (;;) {
        tud_task();
    }
}

void usb_audio_poll_layout(uint8_t want)
{
    static int64_t t_connect;
    notify_host();
    if (atomic_load(&s_key_up) && usb_audio_can_control()) {
        release_key();
    }
    if (atomic_load(&s_switching)) {
        if (esp_timer_get_time() >= t_connect) {
            if (!rate_allowed(want, atomic_load(&s_rate))) {
                atomic_store(&s_rate, AUDIO_RATE_DEFAULT);      // 由電腦重新選擇
            }
            const uint8_t sync = atomic_load(&s_want_sync);
            atomic_store(&s_layout, want);
            atomic_store(&s_sync, sync);
            usb_descriptors_set_layout(want, sync);
            tud_connect();
            atomic_store(&s_switching, false);
            ESP_LOGI(TAG, "reconnected as %s, %s", hrtf_layout_name(want), usb_audio_sync_name(sync));
        }
    } else if (want != atomic_load(&s_layout) || atomic_load(&s_want_sync) != atomic_load(&s_sync)) {
        tud_disconnect();
        atomic_store(&s_streaming, false);
        atomic_store(&s_switching, true);
        t_connect = esp_timer_get_time() + RECONNECT_US;
    }
}

// 回授的單位是每個微幀 (125 us) 的樣本數，16.16 定點。1/65536 個樣本在 48 kHz 相當於 2.5 ppm，
// 因此把捨去的小數留到下一次，長時間的平均值才會準確
void usb_audio_set_feedback(uint32_t fs, float corr)
{
    static uint32_t rest;
    const uint64_t nominal = ((uint64_t)fs << 28) / 8000U;      // 比 16.16 多 12 個小數位元
    const uint64_t v = nominal - (int64_t)(corr * (float)nominal) + rest;
    rest = (uint32_t)v & 0xFFFU;
    (void)tud_audio_n_fb_set(0, (uint32_t)(v >> 12));
}

uint8_t usb_audio_layout(void) { return atomic_load(&s_layout); }
uint8_t usb_audio_sync(void)   { return atomic_load(&s_sync); }
uint8_t usb_audio_get_sync_setting(void) { return atomic_load(&s_want_sync); }
void    usb_audio_set_sync_setting(uint8_t sync) { atomic_store(&s_want_sync, sync < USB_SYNC_COUNT ? sync : (uint8_t)USB_SYNC_FB_1MS); }

const char *usb_audio_sync_name(uint8_t sync)
{
    static const char *const names[USB_SYNC_COUNT] = { "feedback every 1 ms", "feedback every 4 ms", "no feedback" };
    return names[sync < USB_SYNC_COUNT ? sync : USB_SYNC_FB_1MS];
}
void    usb_audio_set_enabled(bool on) { atomic_store(&s_enabled, on); }

void usb_audio_start(ring_t *ring, uint8_t layout)
{
    s_ring = ring;
    atomic_store(&s_layout, layout);
    atomic_store(&s_sync, atomic_load(&s_want_sync));
    usb_descriptors_set_layout(layout, atomic_load(&s_sync));
    xTaskCreatePinnedToCore(usb_task, "usb", USB_TASK_STACK_SIZE, NULL, USB_TASK_PRIORITY, NULL, USB_TASK_CORE);
}

uint32_t usb_audio_rate(void)      { return atomic_load(&s_rate); }
bool     usb_audio_streaming(void) { return atomic_load(&s_streaming); }

void usb_audio_get_status(usb_audio_status_t *s)
{
    s->switching   = atomic_load(&s_switching);
    s->layout      = atomic_load(&s_layout);
    s->mounted     = !s->switching && tud_mounted();
    s->high_speed  = s->mounted && tud_speed_get() == TUSB_SPEED_HIGH;
    s->streaming   = atomic_load(&s_streaming);
    s->rate        = atomic_load(&s_rate);
    s->volume_db   = (float)s_vol_256 / 256.0f;
    s->mute        = s_mute;
    s->packets     = atomic_load(&s_packets);
    s->bad_packets = atomic_load(&s_bad);
    s->vol_sent    = atomic_load(&s_vol_sent);
    s->vol_read    = atomic_load(&s_vol_read);
}
