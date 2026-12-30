#include "room_tuning.h"

#include <string.h>

// 只由畫面與指令任務使用。呼叫端先更新這張表，再以 hrtf_engine_set_params() 套用；
// 存檔任務若讀到更新到一半的表，隨後的參數變更會讓它再存一次
static room_tuning_t s_rooms[ROOM_TUNING_SETS];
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

static void tone_to_params(hrtf_params_t *p, const room_tuning_t *t)     // 立體聲模式使用的三項
{
    p->width = t->width;
    p->bass_db = t->bass_db;
    p->treble_db = t->treble_db;
}

void room_tuning_default(uint32_t room, room_tuning_t *t)
{
    hrtf_params_t d;
    hrtf_params_default(&d);
    from_params(t, &d);                 // Off、Studio 與立體聲模式：不加修飾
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
    for (uint32_t r = 0; r < ROOM_TUNING_SETS; r++) {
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
    if (p->layout == HRTF_LAYOUT_STEREO) {      // 只換房間相關的值，寬度與音調仍是立體聲模式的
        from_params(&s_rooms[ROOM_TUNING_STEREO], p);
        p->room = (uint8_t)room;
        to_params(p, &s_rooms[room]);
        tone_to_params(p, &s_rooms[ROOM_TUNING_STEREO]);
        return;
    }
    from_params(&s_rooms[p->room], p);
    p->room = (uint8_t)room;
    to_params(p, &s_rooms[room]);
}

void room_tuning_set_layout(hrtf_params_t *p, uint32_t layout)
{
    if (!s_ready) room_tuning_reset_all();
    const bool from = p->layout == HRTF_LAYOUT_STEREO, to = layout == HRTF_LAYOUT_STEREO;
    p->layout = (uint8_t)layout;
    if (from == to || p->room >= HRTF_ROOM_COUNT) {
        return;
    }
    if (to) {
        from_params(&s_rooms[p->room], p);
        tone_to_params(p, &s_rooms[ROOM_TUNING_STEREO]);
    } else {
        from_params(&s_rooms[ROOM_TUNING_STEREO], p);
        to_params(p, &s_rooms[p->room]);
    }
}

void room_tuning_reset(hrtf_params_t *p)
{
    hrtf_params_t d;
    room_tuning_t t;
    if (p->layout == HRTF_LAYOUT_STEREO) {
        room_tuning_default(ROOM_TUNING_STEREO, &t);
        tone_to_params(p, &t);
        return;
    }
    hrtf_params_default(&d);
    room_tuning_default(p->room, &t);
    to_params(p, &t);
    p->head_cm = d.head_cm;
    p->height_db = d.height_db;
}

void room_tuning_export(room_tuning_t t[ROOM_TUNING_SETS])
{
    if (!s_ready) room_tuning_reset_all();
    memcpy(t, s_rooms, sizeof(s_rooms));
}

void room_tuning_import(const room_tuning_t t[ROOM_TUNING_SETS])
{
    memcpy(s_rooms, t, sizeof(s_rooms));
    s_ready = true;
}
