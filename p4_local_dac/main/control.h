#pragma once

#include <stdint.h>

// 低優先權控制任務：BRIR 重建、設定儲存 (NVS)、UART / USB CDC 單鍵指令
void control_load_settings(void);   // 開機時呼叫一次 (hrtf_engine_init 之前)
void control_start(void);

// 畫面的語言、配色、視覺化與方向：與聲音設定一起延後寫入 NVS
void control_get_ui_prefs(uint8_t *lang, uint8_t *theme, uint8_t *vis, uint8_t *rot);
void control_set_ui_prefs(uint8_t lang, uint8_t theme, uint8_t vis, uint8_t rot);
uint8_t control_get_brightness(void);           // 背光百分比，同樣延後寫入
void    control_set_brightness(uint8_t pct);
uint8_t control_get_output_rate(void);          // 輸出取樣率：0 = 自動 (與來源相同)，其餘為 rc_rates[] 的編號加 1
void    control_set_output_rate(uint8_t i);
uint8_t control_get_boost(void);                // 數位增益：0 = 原始，其餘每級 +3 dB，共 UI_BOOSTS 種
void    control_set_boost(uint8_t i);
