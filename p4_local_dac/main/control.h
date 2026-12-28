#pragma once

// 低優先權控制任務：BRIR 重建、設定儲存 (NVS)、UART / USB CDC 單鍵指令
void control_load_settings(void);   // 開機時呼叫一次 (hrtf_engine_init 之前)
void control_start(void);
