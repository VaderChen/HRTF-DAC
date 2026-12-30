#include "ui_wifi_card.h"

#include <stdio.h>
#include <string.h>
#include "settings.h"
#include "ui_decor.h"
#include "ui_text.h"

#define CARD_W       420
#define PAD_X        24
#define QR_SIZE      168
#define QR_BORDER    8
#define SHOW_DONE_MS 8000U

static lv_obj_t    *s_card;
static wifi_info_t  s_shown;
static bool         s_any, s_wanted, s_dismissed, s_stale;
static uint32_t     s_since;

static void on_tap(lv_event_t *e)
{
    (void)e;
    s_dismissed = true;                 // 由下一次更新刪除，不在事件中刪除自己
}

static void on_deleted(lv_event_t *e)   // 旋轉畫面時整個螢幕會重建，卡片也一併刪除
{
    if (lv_event_get_target_obj(e) == s_card) {
        s_card = NULL;
    }
}

static int32_t text(int32_t y, const lv_font_t *font, lv_color_t color, const char *t)
{
    lv_obj_t *l = lv_label_create(s_card);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, CARD_W - 2 * PAD_X);
    lv_obj_set_pos(l, PAD_X, y);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_style_text_line_space(l, 4, 0);
    lv_label_set_text(l, t);
    lv_obj_update_layout(l);
    return y + lv_obj_get_height(l);
}

// 字型不含所有文字：網路名稱有英數以外的字元時不顯示
static bool printable(const char *ssid)
{
    for (const char *p = ssid; *p; p++) {
        if ((unsigned char)*p < 0x20U || (unsigned char)*p > 0x7EU) {
            return false;
        }
    }
    return ssid[0] != '\0';
}

static void build(const wifi_info_t *w, const ui_wifi_style_t *st)
{
#define TR(id) ui_text(st->lang, (id))
    char t[192];
    if (s_card) {
        lv_obj_delete(s_card);
    }
    s_card = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_card);
    ui_decor(s_card, DECOR_BUBBLE, 20);
    lv_obj_add_flag(s_card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_card, on_tap, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_card, on_deleted, LV_EVENT_DELETE, NULL);

    int32_t y = 20;
    switch (w->state) {
        case WIFI_ST_SETUP: {
            y = text(y, st->font20, st->text, TR(T_WIFI_SETUP)) + 8;
            y = text(y, st->font16, w->failed ? st->hot : st->muted, TR(w->failed ? T_WIFI_FAILED : T_WIFI_SCAN)) + 14;
            lv_obj_t *qr = lv_qrcode_create(s_card);
            lv_qrcode_set_size(qr, QR_SIZE);
            lv_qrcode_set_dark_color(qr, lv_color_black());
            lv_qrcode_set_light_color(qr, lv_color_white());
            lv_obj_set_style_border_width(qr, QR_BORDER, 0);    // 深色背景上需要白邊才掃得到
            lv_obj_set_style_border_color(qr, lv_color_white(), 0);
            snprintf(t, sizeof(t), "WIFI:T:WPA;S:%s;P:%s;;", w->ap_ssid, w->ap_pass);
            lv_qrcode_update(qr, t, strlen(t));
            lv_obj_align(qr, LV_ALIGN_TOP_MID, 0, y);
            y += QR_SIZE + 2 * QR_BORDER + 14;
            snprintf(t, sizeof(t), "%s  %s", TR(T_WIFI_NETWORK), w->ap_ssid);
            y = text(y, st->font20, st->text, t) + 4;
            snprintf(t, sizeof(t), "%s  %s", TR(T_WIFI_PASSWORD), w->ap_pass);
            y = text(y, st->font20, st->accent, t);
            break;
        }
        case WIFI_ST_CONNECTED:
            y = text(y, st->font20, st->accent, TR(T_WIFI_CONNECTED)) + 6;
            snprintf(t, sizeof(t), TR(T_WIFI_CHOOSE), SETTINGS_DEFAULT_NAME);
            y = text(y, st->font16, st->text, t) + 6;
            snprintf(t, sizeof(t), "IP %s", w->ip);
            y = text(y, st->font16, st->muted, t);
            break;
        case WIFI_ST_NO_RADIO:
            y = text(y, st->font20, st->hot, TR(T_WIFI_NO_RADIO)) + 6;
            y = text(y, st->font16, st->text, TR(T_WIFI_RESTART));
            break;
        default:
            y = text(y, st->font20, st->text, TR(T_WIFI_CONNECTING));
            if (printable(w->ssid)) {
                y = text(y + 6, st->font16, st->muted, w->ssid);
            }
            break;
    }
    lv_obj_set_size(s_card, CARD_W, y + 20);
    lv_obj_center(s_card);
#undef TR
}

void ui_wifi_card_show(void)
{
    s_wanted = true;
    s_dismissed = false;
    s_since = lv_tick_get();
}

void ui_wifi_card_restyle(void) { s_stale = true; }

void ui_wifi_card_update(const wifi_info_t *w, const ui_wifi_style_t *st)
{
    bool show = false, changed = s_stale;
    if (w) {
        if (!s_any || memcmp(w, &s_shown, sizeof(*w)) != 0) {
            if (!s_any || w->state != s_shown.state || w->failed != s_shown.failed) {
                s_dismissed = false;
                s_since = lv_tick_get();
            }
            s_any = changed = true;
            s_shown = *w;
        }
        const bool done = w->state == WIFI_ST_CONNECTED && lv_tick_elaps(s_since) > SHOW_DONE_MS;
        if (w->state == WIFI_ST_SETUP) {
            s_wanted = true;            // 設定後也要顯示連線結果
        } else if (done) {
            s_wanted = false;
        }
        // 開機自動連線或短暫斷線時不打擾，只有使用者操作或需要處理時才顯示
        show = !s_dismissed && (s_wanted || w->state == WIFI_ST_NO_RADIO);
    } else if (s_any) {                 // 離開 AirPlay
        s_any = s_wanted = false;
    }
    if (show && (!s_card || changed)) {
        build(w, st);
    } else if (!show && s_card) {
        lv_obj_delete(s_card);
    }
    s_stale = false;
}
