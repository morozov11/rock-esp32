#pragma once

// Private widget references shared between the PC screen build
// (rock_gui_views_pc.c) and its state renderer (rock_gui_pc_apply.c).
// Both run on the LVGL task or under the LVGL port lock.

#include "rock_gui_pc_internal.h"

typedef struct {
    lv_obj_t *card;
    lv_obj_t *top_row;
    lv_obj_t *dot;
    lv_obj_t *label_lbl;
    lv_obj_t *value_row;
    lv_obj_t *value_lbl;
    lv_obj_t *unit_lbl;
    lv_obj_t *status_lbl;
} pc_card_view_t;

typedef struct {
    lv_obj_t *view;
    lv_obj_t *state_badge;
    lv_obj_t *state_dot;
    lv_obj_t *state_lbl;
    lv_obj_t *body;
    lv_obj_t *banner;
    lv_obj_t *banner_lbl;
    lv_obj_t *grid;
    pc_card_view_t cards[ROCK_GUI_DASHBOARD_MAX_ITEMS];
    lv_obj_t *state_card;
    lv_obj_t *state_icon_lbl;
    lv_obj_t *state_title_lbl;
    lv_obj_t *state_detail_lbl;
} pc_view_t;

extern pc_view_t s_pc;
