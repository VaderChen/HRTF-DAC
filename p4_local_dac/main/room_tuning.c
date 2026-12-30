#include "room_tuning.h"

#include <string.h>

// 只由畫面與指令任務使用。呼叫端先更新這張表，再以 hrtf_engine_set_params() 套用；
// 存檔任務若讀到更新到一半的表，隨後的參數變更會讓它再存一次
static room_tuning_t s_rooms[HRTF_ROOM_COUNT];
static bool          s_ready;

static void from_params(room_tuning_t *t, const hrtf_params_t *p)
{
    *t = (room_tuning_t){
        .ambience = p->ambience, .width = p->width, .center_db = p->center_db, .surround_db = p->surround_db,
        .lfe_db = p->lfe_db, .bass_db = p->bass_db, .treble_db = p->treble_db,
    };
}

static void to_params(hrtf_params_t *p, const room_tuning_t *t)
{
    p->ambience = t->ambience;
    p->width = t->width;
    p->center_db = t->center_db;
    p->surround_db = t->surround_db;
    p->lfe_db = t->lfe_db;
    p->bass_db = t->bass_db;
    p->treble_db = t->treble_db;
}

void room_tuning_default(uint32_t room, room_tuning_t *t)
{
    hrtf_params_t d;
    hrtf_params_default(&d);
    from_params(t, &d);                 // Off 與 Studio：不加修飾
    switch (room) {
        case HRTF_ROOM_CINEMA:          // 重低音用電影院的標準音量，環繞稍強，高音稍柔
            t->lfe_db = 10.0f;
            t->surround_db = 1.5f;
            t->treble_db = -1.5f;
            break;
        case HRTF_ROOM_HALL:            // 舞台較寬、中間較遠，高音因距離而衰減
            t->width = 1.15f;
            t->center_db = -1.5f;
            t->treble_db = -1.0f;
            break;
        default:
            break;
    }
}

void room_tuning_reset_all(void)
{
    for (uint32_t r = 0; r < HRTF_ROOM_COUNT; r++) {
        room_tuning_default(r, &s_rooms[r]);
    }
    s_ready = true;
}

void room_tuning_select(hrtf_params_t *p, uint32_t room)
{
    if (!s_ready) room_tuning_reset_all();
    if (room >= HRTF_ROOM_COUNT || p->room >= HRTF_ROOM_COUNT || room == p->room) {
        return;
    }
    from_params(&s_rooms[p->room], p);
    p->room = (uint8_t)room;
    to_params(p, &s_rooms[room]);
}

void room_tuning_reset(hrtf_params_t *p)
{
    hrtf_params_t d;
    room_tuning_t t;
    hrtf_params_default(&d);
    room_tuning_default(p->room, &t);
    to_params(p, &t);
    p->head_cm = d.head_cm;
    p->height_db = d.height_db;
}

void room_tuning_export(room_tuning_t t[HRTF_ROOM_COUNT])
{
    if (!s_ready) room_tuning_reset_all();
    memcpy(t, s_rooms, sizeof(s_rooms));
}

void room_tuning_import(const room_tuning_t t[HRTF_ROOM_COUNT])
{
    memcpy(s_rooms, t, sizeof(s_rooms));
    s_ready = true;
}
