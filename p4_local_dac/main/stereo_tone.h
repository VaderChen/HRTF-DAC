#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "rate_conv.h"

#define ST_MAX_FRAMES   RC_MAX_IN

// =============================================================================
// 立體聲模式的寬度、低音、高音與數位增益，以來源的取樣率 (44.1 ~ 384 kHz) 處理
//   頻率與增益的意義和 HRTF 模式相同：150 Hz 以上的左右寬度、110 Hz 低頻擱架、6 kHz 高頻擱架
//   全部是預設值時完全不執行，聲音可逐位元直通
//   調整後超過上限的峰值由前視限幅器壓低：聲音延後一段 (約 0.7 ms)，開始與結束時以交叉淡化銜接，沒有跳動
//   每段的樣本數在同一個取樣率下必須固定，且不超過 ST_MAX_FRAMES
// =============================================================================
void  st_reset(uint32_t fs);                                    // 新的取樣率：清除歷史資料，並從預設值開始
// 每段聲音呼叫一次。設定值逐步改變，不產生雜音。回傳 false 表示不需處理，此時送出後改為呼叫 st_keep()
bool  st_update(float width, float bass_db, float treble_db, float boost_db);
void  st_process(float (*x)[2], uint32_t n);                    // 寬度、音調與數位增益
float st_limit(float (*x)[2], uint32_t n, float ceiling);       // 乘上音量之後呼叫；回傳這一段最低的限幅增益
void  st_keep(const void *x, uint32_t n, bool is_float);        // 記住剛送出的一段 (int32 或 float)，開始處理時才能銜接
