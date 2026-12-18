// DASH-05 Weather screen: renders RockServer current conditions and a bounded
// 3-day forecast above the persistent player bar. Every value comes from the
// stored bounded dashboard model and is formatted without blocking work or
// LVGL object creation during updates.

#include "rock_gui_weather_view.h"
#include "rock_ui_tokens.h"
#include "rock_fonts.h"

#include <stdio.h>
#include <string.h>

#define WX_CONTENT_W       768
#define WX_CONTENT_H       (ROCK_TRANSPORT_Y - ROCK_HEADER_HEIGHT - 24) // 281 px
#define WX_HEADER_H        40
#define WX_HEADER_GAP      10
#define WX_BODY_H          (WX_CONTENT_H - WX_HEADER_H - WX_HEADER_GAP)  // 231 px
#define WX_CURRENT_W       344
#define WX_FORECAST_W      (WX_CONTENT_W - WX_CURRENT_W - 12)           // 412 px
#define WX_PANEL_PAD       12
#define WX_ROW_H           54
#define WX_ROW_GAP         5

_Static_assert(WX_BODY_H == 231, "weather content must clear the persistent player bar");
_Static_assert(WX_FORECAST_W == 412, "weather panel geometry");

weather_view_t s_weather;

static lv_obj_t *wx_box(lv_obj_t *parent)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    return obj;
}

static lv_obj_t *wx_panel(lv_obj_t *parent, int32_t w, int32_t h)
{
    lv_obj_t *obj = wx_box(parent);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, ROCK_COLOR_PANEL, 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(obj, ROCK_COLOR_BORDER_SUBTLE, 0);
    lv_obj_set_style_border_width(obj, 1, 0);
    lv_obj_set_style_radius(obj, ROCK_RADIUS_PANEL, 0);
    lv_obj_set_style_pad_all(obj, WX_PANEL_PAD, 0);
    lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_COLUMN);
    return obj;
}

static lv_obj_t *wx_label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color,
                          const char *text)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_label_set_text(lbl, text ? text : "");
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, color, 0);
    return lbl;
}

static lv_obj_t *wx_label_dot(lv_obj_t *parent, int32_t w, int32_t h, const lv_font_t *font,
                              lv_color_t color, const char *text)
{
    lv_obj_t *lbl = wx_label(parent, font, color, text);
    lv_obj_set_size(lbl, w, h);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    return lbl;
}

static lv_obj_t *wx_tile(lv_obj_t *parent, int32_t w, int32_t h, const char *caption)
{
    lv_obj_t *tile = wx_box(parent);
    lv_obj_set_size(tile, w, h);
    lv_obj_set_style_bg_color(tile, ROCK_COLOR_PANEL_2, 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(tile, ROCK_RADIUS_WIDGET, 0);
    lv_obj_set_style_pad_left(tile, 10, 0);
    lv_obj_set_style_pad_right(tile, 10, 0);
    lv_obj_set_flex_flow(tile, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(tile, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
    wx_label_dot(tile, w - 20, 19, &font_inter_14, ROCK_COLOR_MUTED, caption);
    return tile;
}

static void wx_build_header(lv_obj_t *content)
{
    lv_obj_t *header = wx_box(content);
    lv_obj_set_size(header, WX_CONTENT_W, WX_HEADER_H);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(header, 12, 0);

    wx_label(header, &font_inter_24, ROCK_COLOR_FG, "Погода");
    lv_obj_t *sub = wx_label(header, &font_inter_14, ROCK_COLOR_MUTED,
                             "Текущие условия и прогноз");
    lv_obj_set_flex_grow(sub, 1);

    lv_obj_t *badge = wx_box(header);
    lv_obj_set_size(badge, 136, 32);
    lv_obj_set_style_bg_color(badge, ROCK_COLOR_PANEL_2, 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(badge, 1, 0);
    lv_obj_set_style_border_color(badge, ROCK_COLOR_WARN, 0);
    lv_obj_set_style_radius(badge, 16, 0);
    lv_obj_set_flex_flow(badge, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(badge, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(badge, 7, 0);
    s_weather.state_badge = badge;

    lv_obj_t *dot = wx_box(badge);
    lv_obj_set_size(dot, 8, 8);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, ROCK_COLOR_WARN, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    s_weather.state_dot = dot;
    s_weather.state_lbl = wx_label(badge, &font_inter_14, ROCK_COLOR_WARN, "Загрузка");
}

static void wx_build_current(lv_obj_t *body)
{
    lv_obj_t *panel = wx_panel(body, WX_CURRENT_W, WX_BODY_H);
    lv_obj_set_style_pad_row(panel, 5, 0);
    lv_obj_t *top = wx_box(panel);
    lv_obj_set_size(top, 320, 60);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(top, 10, 0);

    lv_obj_t *icon_box = wx_box(top);
    lv_obj_set_size(icon_box, 60, 60);
    lv_obj_set_style_radius(icon_box, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(icon_box, ROCK_COLOR_PANEL_2, 0);
    lv_obj_set_style_bg_opa(icon_box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(icon_box, ROCK_COLOR_BORDER, 0);
    lv_obj_set_style_border_width(icon_box, 1, 0);
    s_weather.cur_icon_lbl = wx_label(icon_box, &font_inter_24, ROCK_COLOR_MUTED,
                                      ROCK_ICON_WEATHER_CLOUD);
    lv_obj_center(s_weather.cur_icon_lbl);

    lv_obj_t *right = wx_box(top);
    lv_obj_set_size(right, 250, 60);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    s_weather.cur_temp_lbl = wx_label_dot(right, 250, 28, &font_inter_24, ROCK_COLOR_FG, "—");
    s_weather.cur_cond_lbl = wx_label_dot(right, 250, 22, &font_inter_18, ROCK_COLOR_MUTED,
                                          "Нет данных");

    lv_obj_t *banner = wx_box(panel);
    lv_obj_set_size(banner, 320, 24);
    lv_obj_set_style_radius(banner, ROCK_RADIUS_WIDGET, 0);
    lv_obj_set_style_bg_color(banner, ROCK_COLOR_PANEL_2, 0);
    lv_obj_set_style_bg_opa(banner, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(banner, ROCK_COLOR_WARN, 0);
    lv_obj_set_style_border_width(banner, 1, 0);
    lv_obj_set_style_pad_left(banner, 8, 0);
    lv_obj_set_style_pad_right(banner, 8, 0);
    lv_obj_set_flex_flow(banner, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(banner, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_weather.cur_banner_lbl = wx_label_dot(banner, 302, 19, &font_inter_14, ROCK_COLOR_WARN, "");
    s_weather.cur_banner = banner;
    lv_obj_add_flag(banner, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *metrics = wx_box(panel);
    lv_obj_set_size(metrics, 320, 46);
    lv_obj_set_flex_flow(metrics, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(metrics, 8, 0);
    lv_obj_t *hum = wx_tile(metrics, 156, 46, "Влажность");
    s_weather.cur_hum_lbl = wx_label_dot(hum, 136, 22, &font_inter_18, ROCK_COLOR_FG, "—");
    lv_obj_t *wind = wx_tile(metrics, 156, 46, "Ветер");
    s_weather.cur_wind_lbl = wx_label_dot(wind, 136, 22, &font_inter_18, ROCK_COLOR_FG, "—");

    lv_obj_t *footer = wx_box(panel);
    lv_obj_set_width(footer, 320);
    lv_obj_set_flex_grow(footer, 1);
    lv_obj_set_flex_flow(footer, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(footer, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    s_weather.cur_observed_lbl = wx_label_dot(footer, 320, 19, &font_inter_14,
                                              ROCK_COLOR_MUTED, "");
    s_weather.cur_updated_lbl = wx_label_dot(footer, 320, 19, &font_inter_14,
                                             ROCK_COLOR_MUTED, "");
    s_weather.cur_reason_lbl = wx_label_dot(footer, 320, 19, &font_inter_14,
                                            ROCK_COLOR_MUTED, "");
    lv_obj_add_flag(s_weather.cur_observed_lbl, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_weather.cur_updated_lbl, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_weather.cur_reason_lbl, LV_OBJ_FLAG_HIDDEN);
}

static void wx_build_row(lv_obj_t *parent, weather_row_t *row)
{
    lv_obj_t *obj = wx_box(parent);
    lv_obj_set_size(obj, 388, WX_ROW_H);
    lv_obj_set_style_bg_color(obj, ROCK_COLOR_PANEL_2, 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(obj, ROCK_RADIUS_WIDGET, 0);
    lv_obj_set_style_pad_left(obj, 10, 0);
    lv_obj_set_style_pad_right(obj, 10, 0);
    lv_obj_set_style_pad_column(obj, 6, 0);
    lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(obj, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    row->row = obj;

    row->date_lbl = wx_label_dot(obj, 50, 22, &font_inter_18, ROCK_COLOR_FG, "—");
    row->icon_lbl = wx_label(obj, &font_inter_18, ROCK_COLOR_MUTED, ROCK_ICON_WEATHER_CLOUD);
    lv_obj_set_size(row->icon_lbl, 22, 22);
    lv_obj_set_style_text_align(row->icon_lbl, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *cond_col = wx_box(obj);
    lv_obj_set_size(cond_col, 182, 42);
    lv_obj_set_flex_flow(cond_col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cond_col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    row->cond_lbl = wx_label_dot(cond_col, 182, 19, &font_inter_14, ROCK_COLOR_FG, "—");
    row->precip_lbl = wx_label_dot(cond_col, 182, 19, &font_inter_14, ROCK_COLOR_MUTED,
                                   "Осадки: —");

    lv_obj_t *temp_col = wx_box(obj);
    lv_obj_set_size(temp_col, 96, 42);
    lv_obj_set_flex_flow(temp_col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(temp_col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    row->hi_lbl = wx_label_dot(temp_col, 96, 19, &font_inter_14, ROCK_COLOR_FG, "—");
    lv_obj_set_style_text_align(row->hi_lbl, LV_TEXT_ALIGN_RIGHT, 0);
    row->lo_lbl = wx_label_dot(temp_col, 96, 19, &font_inter_14, ROCK_COLOR_MUTED, "—");
    lv_obj_set_style_text_align(row->lo_lbl, LV_TEXT_ALIGN_RIGHT, 0);
}

static void wx_build_forecast(lv_obj_t *body)
{
    lv_obj_t *panel = wx_panel(body, WX_FORECAST_W, WX_BODY_H);
    lv_obj_set_style_pad_row(panel, 6, 0);
    lv_obj_t *header = wx_box(panel);
    lv_obj_set_size(header, 388, 24);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    wx_label_dot(header, 120, 22, &font_inter_18, ROCK_COLOR_FG, "Прогноз");
    s_weather.fc_status_lbl = wx_label_dot(header, 260, 19, &font_inter_14, ROCK_COLOR_MUTED, "—");
    lv_obj_set_style_text_align(s_weather.fc_status_lbl, LV_TEXT_ALIGN_RIGHT, 0);

    lv_obj_t *rows = wx_box(panel);
    lv_obj_set_width(rows, 388);
    lv_obj_set_flex_grow(rows, 1);
    lv_obj_set_flex_flow(rows, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(rows, WX_ROW_GAP, 0);
    s_weather.fc_rows = rows;
    for (size_t i = 0; i < ROCK_GUI_DASHBOARD_MAX_FORECAST; i++) {
        wx_build_row(rows, &s_weather.fc_row[i]);
    }

    lv_obj_t *empty = wx_box(panel);
    lv_obj_set_width(empty, 388);
    lv_obj_set_flex_grow(empty, 1);
    lv_obj_set_flex_flow(empty, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(empty, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(empty, ROCK_SPACE_XS, 0);
    s_weather.fc_empty = empty;
    s_weather.fc_empty_title = wx_label_dot(empty, 360, 22, &font_inter_18, ROCK_COLOR_WARN, "");
    lv_obj_set_style_text_align(s_weather.fc_empty_title, LV_TEXT_ALIGN_CENTER, 0);
    s_weather.fc_empty_detail = wx_label_dot(empty, 360, 19, &font_inter_14, ROCK_COLOR_MUTED, "");
    lv_obj_set_style_text_align(s_weather.fc_empty_detail, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_add_flag(empty, LV_OBJ_FLAG_HIDDEN);
}

static void wx_build_state_card(lv_obj_t *content)
{
    lv_obj_t *card = wx_panel(content, WX_CONTENT_W, WX_BODY_H);
    lv_obj_set_style_pad_all(card, 20, 0);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(card, 8, 0);
    s_weather.state_card = card;

    lv_obj_t *circle = wx_box(card);
    lv_obj_set_size(circle, 56, 56);
    lv_obj_set_style_radius(circle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(circle, ROCK_COLOR_PANEL_2, 0);
    lv_obj_set_style_bg_opa(circle, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(circle, ROCK_COLOR_BORDER, 0);
    lv_obj_set_style_border_width(circle, 1, 0);
    s_weather.state_icon_lbl = wx_label(circle, &font_inter_24, ROCK_COLOR_WARN, ROCK_ICON_BOLT);
    lv_obj_center(s_weather.state_icon_lbl);

    s_weather.state_title_lbl = wx_label_dot(card, 680, 22, &font_inter_18,
                                            ROCK_COLOR_FG, "Загрузка");
    lv_obj_set_style_text_align(s_weather.state_title_lbl, LV_TEXT_ALIGN_CENTER, 0);
    s_weather.state_detail_lbl = wx_label(card, &font_inter_14, ROCK_COLOR_MUTED,
                                          "Ожидание данных погоды с RockServer");
    lv_obj_set_width(s_weather.state_detail_lbl, 680);
    lv_label_set_long_mode(s_weather.state_detail_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_weather.state_detail_lbl, LV_TEXT_ALIGN_CENTER, 0);
}

void gui_weather_build(lv_obj_t *parent)
{
    lv_obj_t *view = wx_box(parent);
    lv_obj_set_size(view, 800, ROCK_CONTENT_HEIGHT);
    lv_obj_set_pos(view, 0, 0);
    lv_obj_add_flag(view, LV_OBJ_FLAG_HIDDEN);
    s_weather.view = view;

    lv_obj_t *content = wx_box(view);
    lv_obj_set_size(content, WX_CONTENT_W, WX_CONTENT_H);
    lv_obj_set_pos(content, 16, 12);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(content, WX_HEADER_GAP, 0);

    wx_build_header(content);

    lv_obj_t *body = wx_box(content);
    lv_obj_set_size(body, WX_CONTENT_W, WX_BODY_H);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(body, 12, 0);
    s_weather.body = body;
    wx_build_current(body);
    wx_build_forecast(body);
    wx_build_state_card(content);

    gui_weather_apply_state(gui_dashboard_state_locked());
}

void gui_weather_show(void)
{
    if (s_weather.view) lv_obj_remove_flag(s_weather.view, LV_OBJ_FLAG_HIDDEN);
}

void gui_weather_hide(void)
{
    if (s_weather.view) lv_obj_add_flag(s_weather.view, LV_OBJ_FLAG_HIDDEN);
}
