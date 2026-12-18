#pragma once

// Private widget references shared between the Home screen build
// (rock_gui_views_home.c) and its state renderer (rock_gui_home_apply.c).
// Both run on the LVGL task or under the LVGL port lock.

#include "rock_gui_home_internal.h"

typedef struct {
    lv_obj_t *card;
    lv_obj_t *label_lbl;
    lv_obj_t *value_row;
    lv_obj_t *value_lbl;
    lv_obj_t *unit_lbl;
    lv_obj_t *status_row;
    lv_obj_t *status_dot;
    lv_obj_t *status_lbl;
    lv_obj_t *source_row;
    lv_obj_t *source_pill;
    lv_obj_t *source_dot;
    lv_obj_t *source_lbl;
    lv_obj_t *group_lbl;
} home_card_view_t;

typedef struct {
    lv_obj_t *view;
    lv_obj_t *state_badge;
    lv_obj_t *state_dot;
    lv_obj_t *state_lbl;
    lv_obj_t *body;
    lv_obj_t *banner;
    lv_obj_t *banner_lbl;
    lv_obj_t *grid;
    home_card_view_t cards[ROCK_GUI_DASHBOARD_MAX_ITEMS];
    lv_obj_t *state_card;
    lv_obj_t *state_icon_lbl;
    lv_obj_t *state_title_lbl;
    lv_obj_t *state_detail_lbl;
} home_view_t;

extern home_view_t s_home;
