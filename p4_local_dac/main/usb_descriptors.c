#include <string.h>
#include "tusb.h"
#include "app_config.h"
#include "hrtf_engine.h"
#include "usb_audio.h"

#define USB_VID                     0x303A
#define BCD_DEVICE                  0x0113      // 描述符有變更時遞增，讓電腦重新讀取
// 各格式用不同 PID：作業系統會依 PID 快取描述符與喇叭設定 (S3 版為 0x4051)
#define USB_PID_51                  0x4052
#define USB_PID_71                  0x4053
#define USB_PID_714                 0x4054
#define USB_PID_STEREO              0x4055

enum { ITF_AC = 0, ITF_AS, ITF_CDC, ITF_CDC_DATA, ITF_HID, ITF_TOTAL };
#define EP_AUDIO_OUT                0x01
#define EP_AUDIO_FB                 0x81        // 時脈回授
#define EP_CDC_NOTIF                0x82
#define EP_CDC_OUT                  0x03
#define EP_CDC_IN                   0x83
#define EP_AUDIO_INT                0x84        // 音量 / 靜音變更通知
#define EP_HID                      0x85        // 媒體鍵

// 5.1：FL FR FC LFE BL BR；7.1：再加 SL SR (封包內順序依位元由低到高，即 BL BR 在 SL SR 之前)
// 7.1.4：再加 TFL TFR TBL TBR (天花板)
#define UAC_MASK_51                 0x0000003FUL
#define UAC_MASK_71                 0x0000063FUL
#define UAC_MASK_714                0x0002D63FUL
#define UAC_MASK_STEREO             0x00000003UL

uint16_t g_uac_desc_len;

static tusb_desc_device_t s_device = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = TUSB_CLASS_MISC,
    .bDeviceSubClass    = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol    = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor           = USB_VID,
    .idProduct          = USB_PID_51,
    .bcdDevice          = BCD_DEVICE,
    .iManufacturer      = 1,
    .iProduct           = 2,
    .iSerialNumber      = 3,
    .bNumConfigurations = 1,
};

static const tusb_desc_device_qualifier_t s_qualifier = {
    .bLength            = sizeof(tusb_desc_device_qualifier_t),
    .bDescriptorType    = TUSB_DESC_DEVICE_QUALIFIER,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = TUSB_CLASS_MISC,
    .bDeviceSubClass    = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol    = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .bNumConfigurations = 1,
    .bReserved          = 0,
};

// 媒體鍵：每個位元對應一個 media_key_t，按下為 1
static const uint8_t s_hid_report[] = {
    HID_USAGE_PAGE(HID_USAGE_PAGE_CONSUMER),
    HID_USAGE(HID_USAGE_CONSUMER_CONTROL),
    HID_COLLECTION(HID_COLLECTION_APPLICATION),
        HID_LOGICAL_MIN(0), HID_LOGICAL_MAX(1), HID_REPORT_SIZE(1), HID_REPORT_COUNT(MEDIA_KEYS),
        HID_USAGE(HID_USAGE_CONSUMER_SCAN_PREVIOUS_TRACK),
        HID_USAGE(HID_USAGE_CONSUMER_PLAY_PAUSE),
        HID_USAGE(HID_USAGE_CONSUMER_SCAN_NEXT_TRACK),
        HID_INPUT(HID_DATA | HID_VARIABLE | HID_ABSOLUTE),
        HID_REPORT_COUNT(8 - MEDIA_KEYS),
        HID_INPUT(HID_CONSTANT),
    HID_COLLECTION_END,
};
_Static_assert(MEDIA_PREV == 0 && MEDIA_PLAY_PAUSE == 1 && MEDIA_NEXT == 2, "same order as the usages above");

const uint8_t *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    return s_hid_report;
}

#define FU_LEN(ch)          (6 + ((ch) + 1) * 4)
#define FU_HEAD(ch, master) \
    FU_LEN(ch), TUSB_DESC_CS_INTERFACE, AUDIO_CS_AC_INTERFACE_FEATURE_UNIT, UAC_ENTITY_FEATURE, UAC_ENTITY_INPUT, U32_TO_U8S_LE(master)
#define ZERO4               U32_TO_U8S_LE(0UL)
#define FU_CHANNELS_2       ZERO4, ZERO4, 0x00
#define FU_CHANNELS_6       ZERO4, ZERO4, ZERO4, ZERO4, ZERO4, ZERO4, 0x00
#define FU_CHANNELS_8       ZERO4, ZERO4, ZERO4, ZERO4, ZERO4, ZERO4, ZERO4, ZERO4, 0x00
#define FU_CHANNELS_12      ZERO4, ZERO4, ZERO4, ZERO4, ZERO4, ZERO4, ZERO4, ZERO4, ZERO4, ZERO4, ZERO4, ZERO4, 0x00

#define AC_ENTITIES_LEN(ch) (TUD_AUDIO_DESC_CLK_SRC_LEN + TUD_AUDIO_DESC_INPUT_TERM_LEN + FU_LEN(ch) + TUD_AUDIO_DESC_OUTPUT_TERM_LEN)
#define ALT_LEN \
    (TUD_AUDIO_DESC_STD_AS_INT_LEN + TUD_AUDIO_DESC_CS_AS_INT_LEN + TUD_AUDIO_DESC_TYPE_I_FORMAT_LEN + \
     TUD_AUDIO_DESC_STD_AS_ISO_EP_LEN + TUD_AUDIO_DESC_CS_AS_ISO_EP_LEN + TUD_AUDIO_DESC_STD_AS_ISO_FB_EP_LEN)
#define UAC_LEN(ch, alts) \
    (TUD_AUDIO_DESC_IAD_LEN + TUD_AUDIO_DESC_STD_AC_LEN + TUD_AUDIO_DESC_CS_AC_LEN + AC_ENTITIES_LEN(ch) + TUD_AUDIO_DESC_STD_AC_INT_EP_LEN + \
     TUD_AUDIO_DESC_STD_AS_INT_LEN + (alts) * ALT_LEN)
#define HS_CONFIG_LEN(ch, alts) (TUD_CONFIG_DESC_LEN + UAC_LEN(ch, alts) + TUD_CDC_DESC_LEN + TUD_HID_DESC_LEN)
#define FS_CONFIG_LEN       (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN)

// 時脈為可程式：主機可讀寫取樣率、可讀時脈有效狀態。
// 端點 bInterval 必須為 1 (125 us)：DWC2 驅動固定以相反奇偶微幀排程，間隔 2 以上會漏收封包。
// 非同步 (ASYNC)：以板子的 I2S 時脈為準，每 1 ms 經由回授端點告訴電腦傳送的速度，聲音不必重取樣。
// 每個 ALT 是一種位元深度，電腦會列成不同的格式
#define ALT(alt, ch, mask, bits, ep_size) \
    TUD_AUDIO_DESC_STD_AS_INT(ITF_AS, alt, 2, 0x00), \
    TUD_AUDIO_DESC_CS_AS_INT(UAC_ENTITY_INPUT, AUDIO_CTRL_NONE, AUDIO_FORMAT_TYPE_I, AUDIO_DATA_FORMAT_TYPE_I_PCM, \
                             ch, mask, 0x00), \
    TUD_AUDIO_DESC_TYPE_I_FORMAT(UAC_BYTES_PER_SAMPLE, bits), \
    TUD_AUDIO_DESC_STD_AS_ISO_EP(EP_AUDIO_OUT, \
                                 (uint8_t)(TUSB_XFER_ISOCHRONOUS | TUSB_ISO_EP_ATT_ASYNCHRONOUS | TUSB_ISO_EP_ATT_DATA), \
                                 ep_size, 1), \
    TUD_AUDIO_DESC_CS_AS_ISO_EP(AUDIO_CS_AS_ISO_DATA_EP_ATT_NON_MAX_PACKETS_OK, AUDIO_CTRL_NONE, \
                                AUDIO_CS_AS_ISO_DATA_EP_LOCK_DELAY_UNIT_UNDEFINED, 0x0000), \
    TUD_AUDIO_DESC_STD_AS_ISO_FB_EP(EP_AUDIO_FB, 4, 4)

#define HS_CONFIG(ch, mask, fu_channels, alts, ...) { \
    TUD_CONFIG_DESCRIPTOR(1, ITF_TOTAL, 0, HS_CONFIG_LEN(ch, alts), 0x00, 500), \
    TUD_AUDIO_DESC_IAD(ITF_AC, 2, 0x00), \
    TUD_AUDIO_DESC_STD_AC(ITF_AC, 1, 4), \
    TUD_AUDIO_DESC_CS_AC(0x0200, AUDIO_FUNC_DESKTOP_SPEAKER, AC_ENTITIES_LEN(ch), AUDIO_CS_AS_INTERFACE_CTRL_LATENCY_POS), \
    TUD_AUDIO_DESC_CLK_SRC(UAC_ENTITY_CLOCK, AUDIO_CLOCK_SOURCE_ATT_INT_PRO_CLK, \
                           (AUDIO_CTRL_RW << AUDIO_CLOCK_SOURCE_CTRL_CLK_FRQ_POS) | \
                           (AUDIO_CTRL_R << AUDIO_CLOCK_SOURCE_CTRL_CLK_VAL_POS), 0x00, 0x00), \
    TUD_AUDIO_DESC_INPUT_TERM(UAC_ENTITY_INPUT, AUDIO_TERM_TYPE_USB_STREAMING, 0x00, UAC_ENTITY_CLOCK, \
                              ch, mask, 0x00, 0x00, 0x00), \
    FU_HEAD(ch, (AUDIO_CTRL_RW << AUDIO_FEATURE_UNIT_CTRL_MUTE_POS) | (AUDIO_CTRL_RW << AUDIO_FEATURE_UNIT_CTRL_VOLUME_POS)), \
    fu_channels, \
    TUD_AUDIO_DESC_OUTPUT_TERM(UAC_ENTITY_OUTPUT, AUDIO_TERM_TYPE_OUT_HEADPHONES, 0x00, \
                               UAC_ENTITY_FEATURE, UAC_ENTITY_CLOCK, 0x0000, 0x00), \
    TUD_AUDIO_DESC_STD_AC_INT_EP(EP_AUDIO_INT, 7), \
    TUD_AUDIO_DESC_STD_AS_INT(ITF_AS, 0, 0, 0x00), \
    __VA_ARGS__, \
    TUD_CDC_DESCRIPTOR(ITF_CDC, 5, EP_CDC_NOTIF, 8, EP_CDC_OUT, EP_CDC_IN, 512), \
    TUD_HID_DESCRIPTOR(ITF_HID, 6, HID_ITF_PROTOCOL_NONE, sizeof(s_hid_report), EP_HID, CFG_TUD_HID_EP_BUFSIZE, 7), \
}

static const uint8_t s_config_51[] = HS_CONFIG(6, UAC_MASK_51, FU_CHANNELS_6, 1, ALT(1, 6, UAC_MASK_51, 24, UAC_EP_SIZE_MULTI(6)));
static const uint8_t s_config_71[] = HS_CONFIG(8, UAC_MASK_71, FU_CHANNELS_8, 1, ALT(1, 8, UAC_MASK_71, 24, UAC_EP_SIZE_MULTI(8)));
static const uint8_t s_config_714[] = HS_CONFIG(12, UAC_MASK_714, FU_CHANNELS_12, 1, ALT(1, 12, UAC_MASK_714, 24, UAC_EP_SIZE_MULTI(12)));
static const uint8_t s_config_stereo[] = HS_CONFIG(2, UAC_MASK_STEREO, FU_CHANNELS_2, 2, ALT(1, 2, UAC_MASK_STEREO, 24, UAC_EP_SIZE_STEREO),
                                                   ALT(2, 2, UAC_MASK_STEREO, 32, UAC_EP_SIZE_STEREO));
_Static_assert(sizeof(s_config_51) == HS_CONFIG_LEN(6, 1), "5.1 configuration descriptor length");
_Static_assert(sizeof(s_config_71) == HS_CONFIG_LEN(8, 1), "7.1 configuration descriptor length");
_Static_assert(sizeof(s_config_714) == HS_CONFIG_LEN(12, 1), "7.1.4 configuration descriptor length");
_Static_assert(sizeof(s_config_stereo) == HS_CONFIG_LEN(2, 2), "stereo configuration descriptor length");

typedef struct {
    const uint8_t *config;
    uint16_t       uac_len, pid;
    const char    *product;
} layout_desc_t;

static const layout_desc_t s_layouts[HRTF_LAYOUT_USB_COUNT] = {
    [HRTF_LAYOUT_51]  = { s_config_51,  UAC_LEN(6, 1),  USB_PID_51,  "ESP32-P4 5.1 HRTF" },
    [HRTF_LAYOUT_71]  = { s_config_71,  UAC_LEN(8, 1),  USB_PID_71,  "ESP32-P4 7.1 HRTF" },
    [HRTF_LAYOUT_714] = { s_config_714, UAC_LEN(12, 1), USB_PID_714, "ESP32-P4 7.1.4 HRTF" },
    [HRTF_LAYOUT_STEREO] = { s_config_stereo, UAC_LEN(2, 2), USB_PID_STEREO, "ESP32-P4 Stereo" },
};
static const layout_desc_t *s_cur = &s_layouts[HRTF_LAYOUT_51];

#define CONFIG_MAX (sizeof(s_config_714) > sizeof(s_config_stereo) ? sizeof(s_config_714) : sizeof(s_config_stereo))
static uint8_t s_config[CONFIG_MAX];        // 目前使用的描述符：由上面的常數複製，再依時脈配合方式修改

// 只能在斷線時呼叫
void usb_descriptors_set_layout(uint8_t layout, uint8_t sync)
{
    s_cur = &s_layouts[layout < HRTF_LAYOUT_USB_COUNT ? layout : HRTF_LAYOUT_51];
    const uint8_t *const src = s_cur->config;
    const uint32_t total = tu_u16(src[3], src[2]);
    uint32_t n = 0;
    for (uint32_t i = 0; i < total; i += src[i]) {
        uint8_t *const d = &s_config[n];
        memcpy(d, &src[i], src[i]);
        if (d[1] == TUSB_DESC_INTERFACE && d[2] == ITF_AS && d[4] == 2U && sync == USB_SYNC_NONE) {
            d[4] = 1;                                           // 端點數：只剩音訊資料
        } else if (d[1] == TUSB_DESC_ENDPOINT && d[2] == EP_AUDIO_OUT && sync == USB_SYNC_NONE) {
            d[3] = TUSB_XFER_ISOCHRONOUS | TUSB_ISO_EP_ATT_ADAPTIVE | TUSB_ISO_EP_ATT_DATA;
        } else if (d[1] == TUSB_DESC_ENDPOINT && d[2] == EP_AUDIO_FB) {
            if (sync == USB_SYNC_NONE) {
                continue;
            }
            d[6] = (sync == USB_SYNC_FB_4MS) ? 6 : 4;           // 2^(n-1) 個微幀
        }
        n += src[i];
    }
    s_config[2] = TU_U16_LOW(n);
    s_config[3] = TU_U16_HIGH(n);
    s_device.idProduct = s_cur->pid;
    s_device.bcdDevice = (uint16_t)(BCD_DEVICE + 0x1000U * sync);       // 描述符不同，版本也要不同，主機才不會沿用快取
    g_uac_desc_len = (uint16_t)(s_cur->uac_len - (total - n));
}

// Full-Speed 頻寬放不下 24-bit 5.1：只提供 CDC，畫面會提示改插高速埠
static const uint8_t s_config_fs[] = {
    TUD_CONFIG_DESCRIPTOR(1, 2, 0, FS_CONFIG_LEN, 0x00, 500),
    TUD_CDC_DESCRIPTOR(0, 5, EP_CDC_NOTIF, 8, EP_CDC_OUT, EP_CDC_IN, 64),
};
_Static_assert(sizeof(s_config_fs) == FS_CONFIG_LEN, "FS configuration descriptor length");

const uint8_t *tud_descriptor_device_cb(void) { return (const uint8_t *)&s_device; }
const uint8_t *tud_descriptor_device_qualifier_cb(void) { return (const uint8_t *)&s_qualifier; }

static const uint8_t *config_desc(bool high_speed)
{
    return high_speed ? s_config : s_config_fs;
}

const uint8_t *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    return config_desc(tud_speed_get() == TUSB_SPEED_HIGH);
}

const uint8_t *tud_descriptor_other_speed_configuration_cb(uint8_t index)
{
    (void)index;
    static uint8_t buf[CONFIG_MAX];
    const uint8_t *d = config_desc(tud_speed_get() != TUSB_SPEED_HIGH);
    memcpy(buf, d, tu_u16(d[3], d[2]));
    buf[1] = TUSB_DESC_OTHER_SPEED_CONFIG;
    return buf;
}

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    (void)langid;
    static const char *const str[] = {
        NULL, "ESP32-P4 Audio Lab", NULL, "ESP32P4-HRTF-001", NULL, "ESP32-P4 HRTF Console", "ESP32-P4 HRTF Remote",
    };
    static uint16_t desc[32];
    uint32_t n = 0;
    if (index == 0) {
        desc[1] = 0x0409;
        n = 1;
    } else if (index < sizeof(str) / sizeof(str[0])) {
        const char *t = str[index] ? str[index] : s_cur->product;       // 裝置與音訊介面 (macOS 顯示的是後者) 的名稱隨模式改變
        for (; t[n] && n < 31U; n++) {
            desc[1U + n] = (uint8_t)t[n];
        }
    } else {
        return NULL;
    }
    desc[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2U * n + 2U));
    return desc;
}
