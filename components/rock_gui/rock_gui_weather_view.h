#pragma once

// Private widget references shared between the Weather screen build
// (rock_gui_views_weather.c) and its state renderer (rock_gui_weather_apply.c).
// Both run on the LVGL task or under the LVGL port lock.

#include "rock_gui_weather_internal.h"

typedef struct {
    lv_obj_t *row;
    lv_obj_t *date_lbl;
    lv_obj_t *icon_lbl;
    lv_obj_t *cond_lbl;
    lv_obj_t *precip_lbl;
    lv_obj_t *hi_lbl;
    lv_obj_t *lo_lbl;
} weather_row_t;

typedef struct {
    lv_obj_t *view;
    lv_obj_t *state_badge;
    lv_obj_t *state_dot;
    lv_obj_t *state_lbl;
    lv_obj_t *body;
    lv_obj_t *cur_icon_lbl;
    lv_obj_t *cur_temp_lbl;
    lv_obj_t *cur_cond_lbl;
    lv_obj_t *cur_banner;
    lv_obj_t *cur_banner_lbl;
    lv_obj_t *cur_hum_lbl;
    lv_obj_t *cur_wind_lbl;
    lv_obj_t *cur_observed_lbl;
    lv_obj_t *cur_updated_lbl;
    lv_obj_t *cur_reason_lbl;
    lv_obj_t *fc_status_lbl;
    lv_obj_t *fc_rows;
    lv_obj_t *fc_empty;
    lv_obj_t *fc_empty_title;
    lv_obj_t *fc_empty_detail;
    weather_row_t fc_row[ROCK_GUI_DASHBOARD_MAX_FORECAST];
    lv_obj_t *state_card;
    lv_obj_t *state_icon_lbl;
    lv_obj_t *state_title_lbl;
    lv_obj_t *state_detail_lbl;
} weather_view_t;

extern weather_view_t s_weather;
