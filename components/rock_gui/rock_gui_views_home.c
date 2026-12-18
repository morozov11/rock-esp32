// DASH-07 Home sensors screen: renders up to ROCK_GUI_DASHBOARD_MAX_ITEMS
// bounded smart-home cards (3x2 for up to six, 4x2 for 7-8) above the
// persistent player bar, with a section status badge, freshness banner, source
// badges and state card. All LVGL objects are created once here; updates only
// touch labels/styles.

#include "rock_gui_home_view.h"
#include "rock_ui_tokens.h"
#include "rock_fonts.h"

#include <stdio.h>
#include <string.h>

_Static_assert(HOME_BODY_H == 231, "Home body must clear the persistent player bar");
_Static_assert(HOME_GRID_H == 201, "Home grid geometry");
_Static_assert(HOME_CARD_H * 2 + HOME_ROW_GAP <= HOME_GRID_H, "two card rows must fit the grid");
_Static_assert(HOME_CARD_LABEL_H + HOME_CARD_VALUE_H + HOME_CARD_STATUS_H + HOME_CARD_SOURCE_H ==
                   HOME_CARD_INNER_H,
               "Home card rows must fit the bounded card height");

home_view_t s_home;

static lv_obj_t *home_box(lv_obj_t *parent)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    return obj;
}

static lv_obj_t *home_label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color,
                            const char *text)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_label_set_text(lbl, text ? text : "");
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, color, 0);
    return lbl;
}

static lv_obj_t *home_label_dot(lv_obj_t *parent, int32_t w, int32_t h, const lv_font_t *font,
                                lv_color_t color, const char *text)
{
    lv_obj_t *lbl = home_label(parent, font, color, text);
    lv_obj_set_size(lbl, w, h);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    return lbl;
}

static void home_build_header(lv_obj_t *content)
{
    lv_obj_t *header = home_box(content);
    lv_obj_set_size(header, HOME_CONTENT_W, HOME_HEADER_H);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(header, 12, 0);

    home_label(header, &font_inter_24, ROCK_COLOR_FG, "Дом");
    lv_obj_t *sub = home_label(header, &font_inter_14, ROCK_COLOR_MUTED, "Датчики умного дома");
    lv_obj_set_flex_grow(sub, 1);

    lv_obj_t *badge = home_box(header);
    lv_obj_set_size(badge, 136, 32);
    lv_obj_set_style_bg_color(badge, ROCK_COLOR_PANEL_2, 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(badge, 1, 0);
    lv_obj_set_style_border_color(badge, ROCK_COLOR_WARN, 0);
    lv_obj_set_style_radius(badge, 16, 0);
    lv_obj_set_flex_flow(badge, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(badge, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(badge, 7, 0);
    s_home.state_badge = badge;

    lv_obj_t *dot = home_box(badge);
    lv_obj_set_size(dot, 8, 8);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, ROCK_COLOR_WARN, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    s_home.state_dot = dot;
    s_home.state_lbl = home_label(badge, &font_inter_14, ROCK_COLOR_WARN, "Загрузка");
}

static void home_build_banner(lv_obj_t *body)
{
    lv_obj_t *banner = home_box(body);
    lv_obj_set_size(banner, HOME_CONTENT_W, HOME_BANNER_H);
    lv_obj_set_pos(banner, 0, 0);
    lv_obj_set_style_bg_color(banner, ROCK_COLOR_PANEL_2, 0);
    lv_obj_set_style_bg_opa(banner, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(banner, 1, 0);
    lv_obj_set_style_border_color(banner, ROCK_COLOR_BORDER_SUBTLE, 0);
    lv_obj_set_style_radius(banner, ROCK_RADIUS_WIDGET, 0);
    lv_obj_set_style_pad_left(banner, 10, 0);
    lv_obj_set_style_pad_right(banner, 10, 0);
    lv_obj_set_flex_flow(banner, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(banner, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_home.banner = banner;
    s_home.banner_lbl = home_label_dot(banner, HOME_CONTENT_W - 24, 19, &font_inter_14,
                                       ROCK_COLOR_MUTED, "Ожидание датчиков умного дома");
}

static void home_build_card(lv_obj_t *grid, home_card_view_t *cv)
{
    const int32_t inner_w = 249 - 2 * (HOME_CARD_PAD_X + HOME_CARD_BORDER);
    lv_obj_t *card = home_box(grid);
    lv_obj_set_size(card, 249, HOME_CARD_H);
    lv_obj_set_style_bg_color(card, ROCK_COLOR_PANEL, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, HOME_CARD_BORDER, 0);
    lv_obj_set_style_border_color(card, ROCK_COLOR_BORDER_SUBTLE, 0);
    lv_obj_set_style_radius(card, ROCK_RADIUS_PANEL, 0);
    lv_obj_set_style_pad_left(card, HOME_CARD_PAD_X, 0);
    lv_obj_set_style_pad_right(card, HOME_CARD_PAD_X, 0);
    lv_obj_set_style_pad_top(card, HOME_CARD_PAD_Y, 0);
    lv_obj_set_style_pad_bottom(card, HOME_CARD_PAD_Y, 0);
    lv_obj_set_style_pad_row(card, 0, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    cv->card = card;

    cv->label_lbl = home_label_dot(card, inner_w, HOME_CARD_LABEL_H, &font_inter_18,
                                   ROCK_COLOR_FG, "—");

    lv_obj_t *value_row = home_box(card);
    lv_obj_set_size(value_row, inner_w, HOME_CARD_VALUE_H);
    lv_obj_set_flex_flow(value_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(value_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(value_row, 4, 0);
    cv->value_row = value_row;
    cv->value_lbl = home_label_dot(value_row, 160, HOME_CARD_VALUE_H, &font_inter_24,
                                   ROCK_COLOR_FG, "—");
    cv->unit_lbl = home_label_dot(value_row, 60, 19, &font_inter_14, ROCK_COLOR_MUTED, "");

    lv_obj_t *status_row = home_box(card);
    lv_obj_set_size(status_row, inner_w, HOME_CARD_STATUS_H);
    lv_obj_set_flex_flow(status_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(status_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(status_row, 4, 0);
    cv->status_row = status_row;
    lv_obj_t *dot = home_box(status_row);
    lv_obj_set_size(dot, 8, 8);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, ROCK_COLOR_MUTED, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    cv->status_dot = dot;
    cv->status_lbl = home_label_dot(status_row, inner_w - 12, HOME_CARD_STATUS_H,
                                    &font_inter_14, ROCK_COLOR_MUTED, "Ожидание");

    lv_obj_t *source_row = home_box(card);
    lv_obj_set_size(source_row, inner_w, HOME_CARD_SOURCE_H);
    lv_obj_set_flex_flow(source_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(source_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(source_row, 5, 0);
    cv->source_row = source_row;

    lv_obj_t *pill = home_box(source_row);
    lv_obj_set_size(pill, 118, HOME_CARD_SOURCE_H);
    lv_obj_set_style_bg_color(pill, ROCK_COLOR_PANEL_2, 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(pill, 5, 0);
    lv_obj_set_style_pad_left(pill, 4, 0);
    lv_obj_set_style_pad_right(pill, 4, 0);
    lv_obj_set_style_pad_column(pill, 4, 0);
    lv_obj_set_flex_flow(pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(pill, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    cv->source_pill = pill;

    lv_obj_t *sdot = home_box(pill);
    lv_obj_set_size(sdot, 6, 6);
    lv_obj_set_style_radius(sdot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(sdot, ROCK_COLOR_MUTED, 0);
    lv_obj_set_style_bg_opa(sdot, LV_OPA_COVER, 0);
    cv->source_dot = sdot;
    cv->source_lbl = home_label_dot(pill, 96, HOME_CARD_SOURCE_H, &font_inter_14,
                                    ROCK_COLOR_MUTED, "");
    cv->group_lbl = home_label_dot(source_row, 108, HOME_CARD_SOURCE_H, &font_inter_14,
                                   ROCK_COLOR_MUTED, "");

    lv_obj_add_flag(card, LV_OBJ_FLAG_HIDDEN);
}

static void home_build_body(lv_obj_t *content)
{
    lv_obj_t *body = home_box(content);
    lv_obj_set_size(body, HOME_CONTENT_W, HOME_BODY_H);
    s_home.body = body;
    home_build_banner(body);

    lv_obj_t *grid = home_box(body);
    lv_obj_set_size(grid, HOME_CONTENT_W, HOME_GRID_H);
    lv_obj_set_pos(grid, 0, HOME_BANNER_H + HOME_BANNER_GAP);
    s_home.grid = grid;
    for (size_t i = 0; i < ROCK_GUI_DASHBOARD_MAX_ITEMS; i++) {
        home_build_card(grid, &s_home.cards[i]);
    }
}

static void home_build_state_card(lv_obj_t *content)
{
    lv_obj_t *card = home_box(content);
    lv_obj_set_size(card, HOME_CONTENT_W, HOME_BODY_H);
    lv_obj_set_style_bg_color(card, ROCK_COLOR_PANEL, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, ROCK_COLOR_BORDER_SUBTLE, 0);
    lv_obj_set_style_radius(card, ROCK_RADIUS_PANEL, 0);
    lv_obj_set_style_pad_all(card, 20, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(card, 8, 0);
    s_home.state_card = card;

    lv_obj_t *circle = home_box(card);
    lv_obj_set_size(circle, 56, 56);
    lv_obj_set_style_radius(circle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(circle, ROCK_COLOR_PANEL_2, 0);
    lv_obj_set_style_bg_opa(circle, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(circle, 1, 0);
    lv_obj_set_style_border_color(circle, ROCK_COLOR_BORDER, 0);
    s_home.state_icon_lbl = home_label(circle, &font_inter_24, ROCK_COLOR_WARN, ROCK_ICON_BOLT);
    lv_obj_center(s_home.state_icon_lbl);

    s_home.state_title_lbl = home_label_dot(card, 680, 22, &font_inter_18,
                                            ROCK_COLOR_FG, "Загрузка");
    lv_obj_set_style_text_align(s_home.state_title_lbl, LV_TEXT_ALIGN_CENTER, 0);
    s_home.state_detail_lbl = home_label(card, &font_inter_14, ROCK_COLOR_MUTED,
                                         "Ожидание датчиков умного дома с RockServer");
    lv_obj_set_width(s_home.state_detail_lbl, 680);
    lv_label_set_long_mode(s_home.state_detail_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_home.state_detail_lbl, LV_TEXT_ALIGN_CENTER, 0);
}

void gui_home_build(lv_obj_t *parent)
{
    lv_obj_t *view = home_box(parent);
    lv_obj_set_size(view, 800, ROCK_CONTENT_HEIGHT);
    lv_obj_set_pos(view, 0, 0);
    lv_obj_add_flag(view, LV_OBJ_FLAG_HIDDEN);
    s_home.view = view;

    lv_obj_t *content = home_box(view);
    lv_obj_set_size(content, HOME_CONTENT_W, HOME_CONTENT_H);
    lv_obj_set_pos(content, 16, 12);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(content, HOME_HEADER_GAP, 0);

    home_build_header(content);
    home_build_body(content);
    home_build_state_card(content);

    gui_home_apply_state(gui_dashboard_state_locked());
}

void gui_home_show(void)
{
    if (s_home.view) lv_obj_remove_flag(s_home.view, LV_OBJ_FLAG_HIDDEN);
}

void gui_home_hide(void)
{
    if (s_home.view) lv_obj_add_flag(s_home.view, LV_OBJ_FLAG_HIDDEN);
}
