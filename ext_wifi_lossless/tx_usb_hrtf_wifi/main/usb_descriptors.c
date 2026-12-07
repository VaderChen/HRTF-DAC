#include <string.h>
#include "tusb.h"
#include "tusb_config.h"

// =============================================================================
// USB VID / PID 設定 (使用 Espressif 測試用 VID，開發階段免驅動)
// =============================================================================
#define USB_VID                     0x303A
#define USB_PID                     0x4051  // 自訂 PID 避免與其他 ESP32 裝置快取衝突
#define USB_BCD                     0x0200

// =============================================================================
// 介面編號列舉 (Composite: UAC2 Audio + CDC Debug Serial)
// =============================================================================
enum {
    ITF_NUM_AUDIO_CONTROL = 0,
    ITF_NUM_AUDIO_STREAMING_SPK,
    ITF_NUM_CDC_0,
    ITF_NUM_CDC_0_DATA,
    ITF_NUM_TOTAL
};

// 端點位址分配 (ESP32-S3 USB-OTG 支援多組獨立端點)
#define EPNUM_AUDIO_OUT             0x01    // Isochronous OUT (5.1 PCM)
#define EPNUM_CDC_0_NOTIF           0x82    // Interrupt IN
#define EPNUM_CDC_0_OUT             0x03    // Bulk OUT
#define EPNUM_CDC_0_IN              0x83    // Bulk IN

// UAC2 實體 ID (Entity IDs)
#define UAC2_ENTITY_CLOCK               0x04
#define UAC2_ENTITY_SPK_INPUT_TERMINAL  0x01
#define UAC2_ENTITY_SPK_FEATURE_UNIT    0x02
#define UAC2_ENTITY_SPK_OUTPUT_TERMINAL 0x03

// =============================================================================
// UAC2 5.1 空間聲道位元遮罩 (bmChannelConfig, 32-bit)
// 0x0000003F = FL(0) | FR(1) | FC(2) | LFE(3) | BL(4) | BR(5)
//   -> Windows 10/11 與 macOS CoreAudio 通用度最高的 5.1 Surround 定義
// 若特定播放器需要 Side Left/Right，可改為 0x0000060F (FL|FR|FC|LFE|SL|SR)
// =============================================================================
#define UAC2_51_CHANNEL_CONFIG      0x0000003FUL

// =============================================================================
// 1. 裝置描述符 (Device Descriptor)
//    複合裝置必須使用 IAD 類別代碼 (0xEF / 0x02 / 0x01)
// =============================================================================
static tusb_desc_device_t const desc_device = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = USB_BCD,
    .bDeviceClass       = TUSB_CLASS_MISC,
    .bDeviceSubClass    = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol    = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor           = USB_VID,
    .idProduct          = USB_PID,
    .bcdDevice          = 0x0100,
    .iManufacturer      = 0x01,
    .iProduct           = 0x02,
    .iSerialNumber      = 0x03,
    .bNumConfigurations = 0x01
};

uint8_t const *tud_descriptor_device_cb(void)
{
    return (uint8_t const *)&desc_device;
}

// =============================================================================
// 2. 自訂 6 聲道 Feature Unit 描述符巨集 (長度 = 6 + (6 + 1) * 4 = 34 bytes)
//    bmaControls(0) 啟用主音量 (Volume RW) 與主靜音 (Mute RW)
//    bmaControls(1..6) 設為 0，由主控統一管理
// =============================================================================
#define TUD_AUDIO_DESC_FEATURE_UNIT_SIX_CHANNEL_LEN  (6 + (6 + 1) * 4)

#define TUD_AUDIO_DESC_FEATURE_UNIT_SIX_CHANNEL(_unitid, _srcid, _ctrlch0master, _stridx) \
    TUD_AUDIO_DESC_FEATURE_UNIT_SIX_CHANNEL_LEN, TUSB_DESC_CS_INTERFACE, AUDIO_CS_AC_INTERFACE_FEATURE_UNIT, \
    _unitid, _srcid, \
    U32_TO_U8S_LE(_ctrlch0master), \
    U32_TO_U8S_LE(0x00000000UL), \
    U32_TO_U8S_LE(0x00000000UL), \
    U32_TO_U8S_LE(0x00000000UL), \
    U32_TO_U8S_LE(0x00000000UL), \
    U32_TO_U8S_LE(0x00000000UL), \
    U32_TO_U8S_LE(0x00000000UL), \
    _stridx

// Class-Specific Audio Control 實體總長度 = 8 + 17 + 34 + 12 = 71 bytes
#define UAC2_CS_AC_TOTAL_LEN ( \
    TUD_AUDIO_DESC_CLK_SRC_LEN + \
    TUD_AUDIO_DESC_INPUT_TERM_LEN + \
    TUD_AUDIO_DESC_FEATURE_UNIT_SIX_CHANNEL_LEN + \
    TUD_AUDIO_DESC_OUTPUT_TERM_LEN \
)

// 整體組態描述符總長度 = 9 (Config) + 152 (UAC2 5.1) + 66 (CDC) = 227 bytes
#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + CFG_TUD_AUDIO_FUNC_1_DESC_LEN + TUD_CDC_DESC_LEN)

static uint8_t const desc_configuration[] = {
    // --- Standard Configuration Descriptor (9 bytes) ---
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0x00, 250),

    // =========================================================================
    // UAC2 5.1 聲道揚聲器介面群組 (總計 152 bytes)
    // =========================================================================

    // Interface Association Descriptor (8 bytes)
    TUD_AUDIO_DESC_IAD(ITF_NUM_AUDIO_CONTROL, 0x02, 0x00),

    // Standard Audio Control Interface Descriptor (9 bytes)
    TUD_AUDIO_DESC_STD_AC(ITF_NUM_AUDIO_CONTROL, 0x00, 0x04),

    // Class-Specific AC Interface Header Descriptor (9 bytes)
    TUD_AUDIO_DESC_CS_AC(0x0200, AUDIO_FUNC_DESKTOP_SPEAKER, UAC2_CS_AC_TOTAL_LEN, AUDIO_CS_AS_INTERFACE_CTRL_LATENCY_POS),

    // Clock Source Descriptor (8 bytes) - 內部固定 44.1kHz 時脈
    TUD_AUDIO_DESC_CLK_SRC(UAC2_ENTITY_CLOCK, AUDIO_CLOCK_SOURCE_ATT_INT_FIX_CLK,
                           (AUDIO_CTRL_RW << AUDIO_CLOCK_SOURCE_CTRL_CLK_FRQ_POS), 0x00, 0x00),

    // Input Terminal Descriptor (17 bytes) - USB Streaming 6 聲道 (5.1)
    TUD_AUDIO_DESC_INPUT_TERM(UAC2_ENTITY_SPK_INPUT_TERMINAL, AUDIO_TERM_TYPE_USB_STREAMING, 0x00,
                              UAC2_ENTITY_CLOCK, 6, UAC2_51_CHANNEL_CONFIG, 0x00, 0x00, 0x00),

    // Feature Unit Descriptor (34 bytes) - 6 聲道主音量與靜音控制
    TUD_AUDIO_DESC_FEATURE_UNIT_SIX_CHANNEL(
        UAC2_ENTITY_SPK_FEATURE_UNIT,
        UAC2_ENTITY_SPK_INPUT_TERMINAL,
        (AUDIO_CTRL_RW << AUDIO_FEATURE_UNIT_CTRL_MUTE_POS | AUDIO_CTRL_RW << AUDIO_FEATURE_UNIT_CTRL_VOLUME_POS),
        0x00
    ),

    // Output Terminal Descriptor (12 bytes) - Desktop Speaker / Headphones
    TUD_AUDIO_DESC_OUTPUT_TERM(UAC2_ENTITY_SPK_OUTPUT_TERMINAL, AUDIO_TERM_TYPE_OUT_HEADPHONES, 0x00,
                               UAC2_ENTITY_SPK_FEATURE_UNIT, UAC2_ENTITY_CLOCK, 0x00, 0x00),

    // Audio Streaming Interface - Alternate Setting 0 (Zero-Bandwidth, 9 bytes)
    TUD_AUDIO_DESC_STD_AS_INT(ITF_NUM_AUDIO_STREAMING_SPK, 0x00, 0x00, 0x00),

    // Audio Streaming Interface - Alternate Setting 1 (Active 5.1 PCM, 9 bytes)
    TUD_AUDIO_DESC_STD_AS_INT(ITF_NUM_AUDIO_STREAMING_SPK, 0x01, 0x01, 0x00),

    // Class-Specific AS Interface General Descriptor (16 bytes)
    TUD_AUDIO_DESC_CS_AS_INT(UAC2_ENTITY_SPK_INPUT_TERMINAL, AUDIO_CTRL_NONE,
                             AUDIO_FORMAT_TYPE_I, AUDIO_DATA_FORMAT_TYPE_I_PCM,
                             6, UAC2_51_CHANNEL_CONFIG, 0x00),

    // Class-Specific AS Format Type I Descriptor (6 bytes): 2 bytes/slot, 16-bit
    TUD_AUDIO_DESC_TYPE_I_FORMAT(CFG_TUD_AUDIO_FUNC_1_N_BYTES_PER_SAMPLE_RX, 16),

    // Standard AS Isochronous Audio Data Endpoint Descriptor (7 bytes)
    TUD_AUDIO_DESC_STD_AS_ISO_EP(
        EPNUM_AUDIO_OUT,
        (uint8_t)(TUSB_XFER_ISOCHRONOUS | TUSB_ISO_EP_ATT_ADAPTIVE | TUSB_ISO_EP_ATT_DATA),
        CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX,
        0x01
    ),

    // Class-Specific AS Isochronous Audio Data Endpoint Descriptor (8 bytes)
    TUD_AUDIO_DESC_CS_AS_ISO_EP(
        AUDIO_CS_AS_ISO_DATA_EP_ATT_NON_MAX_PACKETS_OK,
        AUDIO_CTRL_NONE,
        AUDIO_CS_AS_ISO_DATA_EP_LOCK_DELAY_UNIT_UNDEFINED,
        0x0000
    ),

    // =========================================================================
    // CDC ACM 除錯序列埠介面群組 (66 bytes)
    // =========================================================================
    TUD_CDC_DESCRIPTOR(ITF_NUM_CDC_0, 0x05, EPNUM_CDC_0_NOTIF, 8,
                       EPNUM_CDC_0_OUT, EPNUM_CDC_0_IN, CFG_TUD_CDC_EP_BUFSIZE),
};

uint8_t const *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    return desc_configuration;
}

// =============================================================================
// 3. 字串描述符 (String Descriptors)
// =============================================================================
static char const *string_desc_arr[] = {
    (const char[]){ 0x09, 0x04 },       // 0: English (0x0409)
    "ESP32-S3 Audio Lab",               // 1: Manufacturer
    "ESP32 5.1 HRTF Audio",             // 2: Product
    "ESP32S3-HRTF-51-001",              // 3: Serial Number
    "ESP32 5.1 HRTF Audio",             // 4: UAC2 Interface
    "ESP32-S3 Debug Console (CDC)",     // 5: CDC Interface
};

static uint16_t _desc_str[32];

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    (void)langid;
    uint8_t chr_count;

    if (index == 0) {
        memcpy(&_desc_str[1], string_desc_arr[0], 2);
        chr_count = 1;
    } else {
        if (index >= sizeof(string_desc_arr) / sizeof(string_desc_arr[0])) {
            return NULL;
        }
        const char *str = string_desc_arr[index];
        chr_count = (uint8_t)strlen(str);
        if (chr_count > 31) {
            chr_count = 31;
        }
        for (uint8_t i = 0; i < chr_count; i++) {
            _desc_str[1 + i] = str[i];
        }
    }

    _desc_str[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * chr_count + 2));
    return _desc_str;
}
