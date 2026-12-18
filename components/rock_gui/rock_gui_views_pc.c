// DASH-06 PC screen: renders up to ROCK_GUI_DASHBOARD_MAX_ITEMS bounded PC
// metric cards (default six in a 3x2 grid, 4x2 for 7-8) above the persistent
// player bar, with a section status badge, freshness banner and state card.
// All LVGL objects are created once here; updates only touch labels/styles.

#include "rock_gui_pc_view.h"
#include "rock_ui_tokens.h"
#include "rock_fonts.h"

#include <stdio.h>
#include <string.h>

_Static_assert(PC_BODY_H == 231, "PC body must clear the persistent player bar");
_Static_assert(PC_GRID_H == 201, "PC grid geometry");
_Static_assert(PC_CARD_H * 2 + PC_ROW_GAP <= PC_GRID_H, "two card rows must fit the grid");

pc_view_t s_pc;

static lv_obj_t *pc_box(lv_obj_t *parent)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    return obj;
}

static lv_obj_t *pc_label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color,
                          const char *text)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_label_set_text(lbl, text ? text : "");
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, color, 0);
    return lbl;
}

static lv_obj_t *pc_label_dot(lv_obj_t *parent, int32_t w, int32_t h, const lv_font_t *font,
                              lv_color_t color, const char *text)
{
    lv_obj_t *lbl = pc_label(parent, font, color, text);
    lv_obj_set_size(lbl, w, h);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    return lbl;
}

static void pc_build_header(lv_obj_t *content)
{
    lv_obj_t *header = pc_box(content);
    lv_obj_set_size(header, PC_CONTENT_W, PC_HEADER_H);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(header, 12, 0);

    pc_label(header, &font_inter_24, ROCK_COLOR_FG, "ПК");
    lv_obj_t *sub = pc_label(header, &font_inter_14, ROCK_COLOR_MUTED, "Метрики компьютера");
    lv_obj_set_flex_grow(sub, 1);

    lv_obj_t *badge = pc_box(header);
    lv_obj_set_size(badge, 136, 32);
    lv_obj_set_style_bg_color(badge, ROCK_COLOR_PANEL_2, 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(badge, 1, 0);
    lv_obj_set_style_border_color(badge, ROCK_COLOR_WARN, 0);
    lv_obj_set_style_radius(badge, 16, 0);
    lv_obj_set_flex_flow(badge, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(badge, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(badge, 7, 0);
    s_pc.state_badge = badge;

    lv_obj_t *dot = pc_box(badge);
    lv_obj_set_size(dot, 8, 8);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, ROCK_COLOR_WARN, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    s_pc.state_dot = dot;
    s_pc.state_lbl = pc_label(badge, &font_inter_14, ROCK_COLOR_WARN, "Загрузка");
}

static void pc_build_banner(lv_obj_t *body)
{
    lv_obj_t *banner = pc_box(body);
    lv_obj_set_size(banner, PC_CONTENT_W, PC_BANNER_H);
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
    s_pc.banner = banner;
    s_pc.banner_lbl = pc_label_dot(banner, PC_CONTENT_W - 22, 19, &font_inter_14,
                                   ROCK_COLOR_MUTED, "Ожидание метрик ПК");
}

static void pc_build_card(lv_obj_t *grid, pc_card_view_t *cv)
{
    lv_obj_t *card = pc_box(grid);
    lv_obj_set_size(card, 249, PC_CARD_H);
    lv_obj_set_style_bg_color(card, ROCK_COLOR_PANEL, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, ROCK_COLOR_BORDER_SUBTLE, 0);
    lv_obj_set_style_radius(card, ROCK_RADIUS_PANEL, 0);
    lv_obj_set_style_pad_all(card, 10, 0);
    lv_obj_set_style_pad_row(card, 2, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    cv->card = card;

    lv_obj_t *top = pc_box(card);
    lv_obj_set_size(top, 229, 22);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(top, 6, 0);
    cv->top_row = top;

    lv_obj_t *dot = pc_box(top);
    lv_obj_set_size(dot, 8, 8);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, ROCK_COLOR_MUTED, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    cv->dot = dot;
    cv->label_lbl = pc_label_dot(top, 215, 22, &font_inter_18, ROCK_COLOR_FG, "—");

    lv_obj_t *row = pc_box(card);
    lv_obj_set_size(row, 229, 30);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 4, 0);
    cv->value_row = row;
    cv->value_lbl = pc_label_dot(row, 160, 28, &font_inter_24, ROCK_COLOR_FG, "—");
    cv->unit_lbl = pc_label_dot(row, 60, 19, &font_inter_14, ROCK_COLOR_MUTED, "");

    cv->status_lbl = pc_label_dot(card, 229, 19, &font_inter_14, ROCK_COLOR_MUTED, "Ожидание");
    lv_obj_add_flag(card, LV_OBJ_FLAG_HIDDEN);
}

static void pc_build_body(lv_obj_t *content)
{
    lv_obj_t *body = pc_box(content);
    lv_obj_set_size(body, PC_CONTENT_W, PC_BODY_H);
    s_pc.body = body;
    pc_build_banner(body);

    lv_obj_t *grid = pc_box(body);
    lv_obj_set_size(grid, PC_CONTENT_W, PC_GRID_H);
    lv_obj_set_pos(grid, 0, PC_BANNER_H + PC_BANNER_GAP);
    s_pc.grid = grid;
    for (size_t i = 0; i < ROCK_GUI_DASHBOARD_MAX_ITEMS; i++) {
        pc_build_card(grid, &s_pc.cards[i]);
    }
}

static void pc_build_state_card(lv_obj_t *content)
{
    lv_obj_t *card = pc_box(content);
    lv_obj_set_size(card, PC_CONTENT_W, PC_BODY_H);
    lv_obj_set_style_bg_color(card, ROCK_COLOR_PANEL, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, ROCK_COLOR_BORDER_SUBTLE, 0);
    lv_obj_set_style_radius(card, ROCK_RADIUS_PANEL, 0);
    lv_obj_set_style_pad_all(card, 20, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(card, 8, 0);
    s_pc.state_card = card;

    lv_obj_t *circle = pc_box(card);
    lv_obj_set_size(circle, 56, 56);
    lv_obj_set_style_radius(circle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(circle, ROCK_COLOR_PANEL_2, 0);
    lv_obj_set_style_bg_opa(circle, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(circle, 1, 0);
    lv_obj_set_style_border_color(circle, ROCK_COLOR_BORDER, 0);
    s_pc.state_icon_lbl = pc_label(circle, &font_inter_24, ROCK_COLOR_WARN, ROCK_ICON_BOLT);
    lv_obj_center(s_pc.state_icon_lbl);

    s_pc.state_title_lbl = pc_label_dot(card, 680, 22, &font_inter_18,
                                        ROCK_COLOR_FG, "Загрузка");
    lv_obj_set_style_text_align(s_pc.state_title_lbl, LV_TEXT_ALIGN_CENTER, 0);
    s_pc.state_detail_lbl = pc_label(card, &font_inter_14, ROCK_COLOR_MUTED,
                                     "Ожидание метрик ПК с RockServer");
    lv_obj_set_width(s_pc.state_detail_lbl, 680);
    lv_label_set_long_mode(s_pc.state_detail_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_pc.state_detail_lbl, LV_TEXT_ALIGN_CENTER, 0);
}

void gui_pc_build(lv_obj_t *parent)
{
    lv_obj_t *view = pc_box(parent);
    lv_obj_set_size(view, 800, ROCK_CONTENT_HEIGHT);
    lv_obj_set_pos(view, 0, 0);
    lv_obj_add_flag(view, LV_OBJ_FLAG_HIDDEN);
    s_pc.view = view;

    lv_obj_t *content = pc_box(view);
    lv_obj_set_size(content, PC_CONTENT_W, PC_CONTENT_H);
    lv_obj_set_pos(content, 16, 12);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(content, PC_HEADER_GAP, 0);

    pc_build_header(content);
    pc_build_body(content);
    pc_build_state_card(content);

    gui_pc_apply_state(gui_dashboard_state_locked());
}

void gui_pc_show(void)
{
    if (s_pc.view) lv_obj_remove_flag(s_pc.view, LV_OBJ_FLAG_HIDDEN);
}

void gui_pc_hide(void)
{
    if (s_pc.view) lv_obj_add_flag(s_pc.view, LV_OBJ_FLAG_HIDDEN);
}
