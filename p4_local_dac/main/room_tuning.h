// 每個房間各有一組調整值，切換房間時一起切換；調整過的值各自記住
// 頭圍與前方高度依聽者而定，與房間無關，所有房間共用
#pragma once

#include "hrtf_engine.h"

typedef struct {
    float ambience, width, center_db, surround_db, lfe_db, bass_db, treble_db;      // 意義與範圍同 hrtf_params_t
} room_tuning_t;

void room_tuning_default(uint32_t room, room_tuning_t *t);
void room_tuning_select(hrtf_params_t *p, uint32_t room);   // 記住目前房間的值，換成 room 的值
void room_tuning_reset(hrtf_params_t *p);                   // 目前房間、頭圍與前方高度回到預設，不換房間
void room_tuning_reset_all(void);

// 存檔用。目前房間的值以 hrtf_params_t 為準，表中的要到離開該房間時才更新
void room_tuning_export(room_tuning_t t[HRTF_ROOM_COUNT]);
void room_tuning_import(const room_tuning_t t[HRTF_ROOM_COUNT]);
