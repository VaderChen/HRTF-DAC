#pragma once

#include <stdbool.h>
#include <stdint.h>

// =============================================================================
// 取樣率轉換：44.1、48、88.2、96、176.4、192、352.8、384 kHz 之間任意轉換 (立體聲，float)
//   同一系列 (44.1 或 48 的倍數)：串接 ×2 半頻帶濾波器
//   不同系列，或需要追蹤來源時脈：在兩倍以上的取樣率做分數重取樣，濾波器的過渡帶寬，品質高且運算少
//   來源的可聽頻段 (20 kHz) 平坦；內插不會增加原本沒有的細節
// =============================================================================
#define RC_RATES            8U
#define RC_CHUNK            32U                 // 44.1 / 48 kHz 時每次處理的幀數，更高的取樣率依倍數增加
#define RC_MAX_IN           (RC_CHUNK * 8U)
#define RC_MAX_OUT          (RC_CHUNK * 8U * 111U / 100U + 24U)     // 44.1 -> 48 系列時輸出較多，另留時脈微調的餘裕

extern const uint32_t rc_rates[RC_RATES];       // 由低到高，單位 Hz
bool     rc_rate_valid(uint32_t fs);
uint32_t rc_level(uint32_t fs);                 // 0 ~ 3：是 44.1 / 48 kHz 的 2^n 倍

// 輸出取樣率的設定，依畫面上的順序：0 = 自動 (與來源相同)、1 = 來源的 2 倍、2 = 來源的 4 倍，接著是 rc_rates[]
#define RC_OUT_FIXED        3U                  // rc_rates[0] 的編號
#define RC_OUT_SETTINGS     (RC_OUT_FIXED + RC_RATES)
uint32_t rc_output_rate(uint32_t setting, uint32_t fs);     // fs 為來源的取樣率。倍數超過上限時，用同系列的最高取樣率
static inline uint32_t rc_chunk(uint32_t fs_in) { return RC_CHUNK << rc_level(fs_in); }

void     rc_init(void);
void     rc_config(uint32_t fs_in, uint32_t fs_out, bool track);    // track：需要以 rc_set_corr() 微調比例。同時清除歷史資料
bool     rc_bypassed(void);                     // 輸入與輸出相同，不需呼叫 rc_process()
void     rc_set_corr(float corr);               // 時脈微調，見 drift_t
uint32_t rc_process(const float (*in)[2], uint32_t n, float (*out)[2]);     // n 不超過 rc_chunk(fs_in)；回傳輸出幀數，不超過 RC_MAX_OUT
