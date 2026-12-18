// DASH-06 PC screen state renderer: copies bounded model fields into the
// prebuilt LVGL widgets. No object creation, allocation or I/O happens here;
// missing/unavailable/unknown values render as "—", and stale/offline data is
// always dimmed and explicitly labeled instead of looking current.

#include "rock_gui_pc_view.h"
#include "rock_ui_tokens.h"
#include "rock_fonts.h"

#include <stdio.h>
#include <string.h>

typedef enum {
    PC_CARD_FRESH = 0,
    PC_CARD_STALE,
    PC_CARD_OFFLINE,
    PC_CARD_UNAVAILABLE,
    PC_CARD_UNKNOWN,
} pc_card_state_t;

typedef struct {
    const char *status_text;
    lv_color_t status_color;
    lv_color_t label_color;
    lv_color_t value_color;
    lv_color_t border_color;
} pc_card_style_t;

static void pc_set_badge(const char *label, lv_color_t color)
{
    if (!s_pc.state_lbl) return;
    lv_label_set_text(s_pc.state_lbl, label);
    lv_obj_set_style_text_color(s_pc.state_lbl, color, 0);
    if (s_pc.state_dot) lv_obj_set_style_bg_color(s_pc.state_dot, color, 0);
    if (s_pc.state_badge) lv_obj_set_style_border_color(s_pc.state_badge, color, 0);
}

static void pc_set_banner(const char *text, lv_color_t text_color, lv_color_t border_color)
{
    if (!s_pc.banner_lbl) return;
    lv_label_set_text(s_pc.banner_lbl, text ? text : "");
    lv_obj_set_style_text_color(s_pc.banner_lbl, text_color, 0);
    if (s_pc.banner) lv_obj_set_style_border_color(s_pc.banner, border_color, 0);
}

static void pc_show_state_card(const char *badge, lv_color_t badge_color, const char *icon,
                               lv_color_t icon_color, const char *title, const char *detail)
{
    pc_set_badge(badge, badge_color);
    lv_label_set_text(s_pc.state_icon_lbl, icon);
    lv_obj_set_style_text_color(s_pc.state_icon_lbl, icon_color, 0);
    lv_label_set_text(s_pc.state_title_lbl, title);
    lv_label_set_text(s_pc.state_detail_lbl, detail);
    lv_obj_add_flag(s_pc.body, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_pc.state_card, LV_OBJ_FLAG_HIDDEN);
}

static void pc_compose_detail(char *out, size_t cap, const char *reason, const char *diagnostic)
{
    const char *r = gui_pc_reason_text(reason);
    const char *d = gui_pc_reason_text(diagnostic);
    if (r && d && strcmp(r, d) != 0) {
        snprintf(out, cap, "%s • %s", r, d);
    } else if (r) {
        snprintf(out, cap, "%s", r);
    } else if (d) {
        snprintf(out, cap, "%s", d);
    } else if (out && cap) {
        out[0] = '\0';
    }
}

static const char *pc_reason_detail(const char *reason)
{
    const char *text = gui_pc_reason_text(reason);
    return (text && text[0]) ? text : NULL;
}

static void pc_layout_cards(uint32_t count, int32_t *out_card_w)
{
    uint32_t cols = count <= 3 ? (count ? count : 1) : (count <= 6 ? 3 : 4);
    int32_t gap = count <= 6 ? 10 : 8;
    int32_t width = (PC_CONTENT_W - (int32_t)(cols - 1) * gap) / (int32_t)cols;
    if (out_card_w) *out_card_w = width;

    for (uint32_t i = 0; i < ROCK_GUI_DASHBOARD_MAX_ITEMS; i++) {
        pc_card_view_t *cv = &s_pc.cards[i];
        if (i >= count) {
            lv_obj_add_flag(cv->card, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(cv->card, LV_OBJ_FLAG_HIDDEN);
        uint32_t row = i / cols;
        uint32_t col = i % cols;
        lv_obj_set_pos(cv->card, (int32_t)col * (width + gap),
                       (int32_t)row * (PC_CARD_H + PC_ROW_GAP));
        lv_obj_set_size(cv->card, width, PC_CARD_H);
    }
}

static pc_card_state_t pc_classify_card(const rock_gui_dashboard_card_t *card,
                                         bool offline, bool global_stale, char *num,
                                         size_t num_cap)
{
    bool number_ok = card->has_value &&
                     gui_pc_format_number(card->value, num, num_cap);
    if (card->quality == ROCK_GUI_DASHBOARD_QUALITY_UNKNOWN) {
        snprintf(num, num_cap, "—");
        return PC_CARD_UNKNOWN;
    }
    if (!number_ok || card->quality != ROCK_GUI_DASHBOARD_QUALITY_OK ||
        card->freshness == ROCK_GUI_DASHBOARD_FRESHNESS_UNAVAILABLE) {
        snprintf(num, num_cap, "—");
        return PC_CARD_UNAVAILABLE;
    }
    if (offline) return PC_CARD_OFFLINE;
    if (global_stale || card->freshness == ROCK_GUI_DASHBOARD_FRESHNESS_STALE) {
        return PC_CARD_STALE;
    }
    return PC_CARD_FRESH;
}

static pc_card_style_t pc_card_style(pc_card_state_t state)
{
    pc_card_style_t style = {
        .status_text = "Актуально",
        .status_color = ROCK_COLOR_GREEN,
        .label_color = ROCK_COLOR_FG,
        .value_color = ROCK_COLOR_FG,
        .border_color = ROCK_COLOR_BORDER_SUBTLE,
    };
    switch (state) {
        case PC_CARD_STALE:
            style.status_text = "Устарело";
            style.status_color = ROCK_COLOR_WARN;
            style.label_color = ROCK_COLOR_MUTED;
            style.value_color = ROCK_COLOR_MUTED;
            style.border_color = ROCK_COLOR_WARN;
            break;
        case PC_CARD_OFFLINE:
            style.status_text = "Офлайн";
            style.status_color = ROCK_COLOR_MUTED;
            style.label_color = ROCK_COLOR_MUTED;
            style.value_color = ROCK_COLOR_MUTED;
            style.border_color = ROCK_COLOR_BORDER_SUBTLE;
            break;
        case PC_CARD_UNAVAILABLE:
            style.status_text = "Недоступно";
            style.status_color = ROCK_COLOR_ERROR;
            style.label_color = ROCK_COLOR_MUTED;
            style.value_color = ROCK_COLOR_MUTED;
            style.border_color = ROCK_COLOR_BORDER_SUBTLE;
            break;
        case PC_CARD_UNKNOWN:
            style.status_text = "Неизвестно";
            style.status_color = ROCK_COLOR_WARN;
            style.label_color = ROCK_COLOR_MUTED;
            style.value_color = ROCK_COLOR_MUTED;
            style.border_color = ROCK_COLOR_WARN;
            break;
        case PC_CARD_FRESH:
        default:
            break;
    }
    return style;
}

static int32_t pc_measure_unit(const char *unit, int32_t max_width)
{
    lv_point_t size = { .x = 0, .y = 0 };
    lv_text_get_size(&size, unit, &font_inter_14, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    int32_t width = size.x < 8 ? 8 : size.x;
    if (width > max_width) width = max_width;
    return width;
}

static void pc_apply_card(pc_card_view_t *cv, const rock_gui_dashboard_card_t *card,
                          int32_t card_w, bool offline, bool global_stale)
{
    const int32_t inner_w = card_w - 20;
    char num[32];
    pc_card_state_t state = pc_classify_card(card, offline, global_stale, num, sizeof(num));
    pc_card_style_t style = pc_card_style(state);
    bool show_unit = state != PC_CARD_UNAVAILABLE && state != PC_CARD_UNKNOWN &&
                     card->unit[0] != '\0';

    lv_obj_set_style_border_color(cv->card, style.border_color, 0);
    lv_obj_set_width(cv->top_row, inner_w);
    lv_obj_set_width(cv->label_lbl, inner_w - 14);
    lv_obj_set_width(cv->value_row, inner_w);
    lv_obj_set_width(cv->status_lbl, inner_w);

    lv_label_set_text(cv->label_lbl, card->label[0] ? card->label : "—");
    lv_obj_set_style_text_color(cv->label_lbl, style.label_color, 0);

    lv_label_set_text(cv->value_lbl, num);
    lv_obj_set_style_text_color(cv->value_lbl, style.value_color, 0);
    lv_obj_set_style_text_font(cv->value_lbl,
                               strlen(num) > 6 ? &font_inter_18 : &font_inter_24, 0);
    lv_obj_set_style_bg_color(cv->dot, style.status_color, 0);

    int32_t max_unit_w = inner_w / 2;
    if (show_unit) {
        int32_t unit_w = pc_measure_unit(card->unit, max_unit_w);
        int32_t value_w = inner_w - unit_w - 4;
        if (value_w < 24) value_w = 24;
        lv_obj_set_width(cv->value_lbl, value_w);
        lv_obj_set_width(cv->unit_lbl, unit_w);
        lv_label_set_text(cv->unit_lbl, card->unit);
        lv_obj_remove_flag(cv->unit_lbl, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_set_width(cv->value_lbl, inner_w);
        lv_obj_add_flag(cv->unit_lbl, LV_OBJ_FLAG_HIDDEN);
    }

    lv_label_set_text(cv->status_lbl, style.status_text);
    lv_obj_set_style_text_color(cv->status_lbl, style.status_color, 0);
}

static void pc_apply_fresh_banner(const rock_gui_dashboard_sensor_section_t *section,
                                  uint32_t count)
{
    char ts[32];
    char buf[160];
    if (gui_pc_format_timestamp(section->updated_at, ts, sizeof(ts))) {
        snprintf(buf, sizeof(buf), "Обновлено: %s • карточек: %u", ts, (unsigned)count);
    } else {
        snprintf(buf, sizeof(buf), "Актуально • карточек: %u", (unsigned)count);
    }
    pc_set_banner(buf, ROCK_COLOR_MUTED, ROCK_COLOR_BORDER_SUBTLE);
}

static void pc_apply_degraded_banner(const char *prefix, const char *fallback,
                                     const char *reason)
{
    char buf[192];
    const char *detail = pc_reason_detail(reason);
    snprintf(buf, sizeof(buf), "%s • %s", prefix, detail ? detail : fallback);
    pc_set_banner(buf, ROCK_COLOR_WARN, ROCK_COLOR_WARN);
}

static bool pc_card_degraded(const rock_gui_dashboard_card_t *card)
{
    return !card->has_value || card->quality != ROCK_GUI_DASHBOARD_QUALITY_OK ||
           card->freshness != ROCK_GUI_DASHBOARD_FRESHNESS_FRESH;
}

static void pc_apply_content(const rock_gui_dashboard_model_t *model,
                              const rock_gui_dashboard_sensor_section_t *section,
                              uint32_t count)
{
    bool offline = model->state == ROCK_GUI_DASHBOARD_STATE_OFFLINE;
    bool transport_stale = !offline && model->state != ROCK_GUI_DASHBOARD_STATE_READY;
    bool section_stale = section->status == ROCK_GUI_DASHBOARD_SECTION_STALE;
    bool global_stale = transport_stale || section_stale;
    bool any_degraded = false;
    for (uint32_t i = 0; i < count; i++) {
        if (pc_card_degraded(&section->items[i])) any_degraded = true;
    }
    bool partial = gui_pc_reason_is_partial(section->reason) ||
                   (section->status == ROCK_GUI_DASHBOARD_SECTION_FRESH && any_degraded);

    lv_obj_remove_flag(s_pc.body, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_pc.state_card, LV_OBJ_FLAG_HIDDEN);

    if (offline) {
        pc_set_badge("Офлайн", ROCK_COLOR_MUTED);
        pc_set_banner("Офлайн • показан сохранённый кэш", ROCK_COLOR_MUTED,
                      ROCK_COLOR_BORDER_SUBTLE);
    } else if (global_stale) {
        pc_set_badge("Устарело", ROCK_COLOR_WARN);
        pc_apply_degraded_banner("Устарело", "данные неактуальны", section->reason);
    } else if (partial) {
        pc_set_badge("Частично", ROCK_COLOR_WARN);
        pc_apply_degraded_banner("Частично", "часть метрик недоступна", section->reason);
    } else {
        pc_set_badge("Актуально", ROCK_COLOR_GREEN);
        pc_apply_fresh_banner(section, count);
    }

    int32_t card_w = 249;
    pc_layout_cards(count, &card_w);
    for (uint32_t i = 0; i < count; i++) {
        pc_apply_card(&s_pc.cards[i], &section->items[i], card_w, offline, global_stale);
    }
}

static void pc_apply_no_content(const rock_gui_dashboard_model_t *model,
                                const rock_gui_dashboard_sensor_section_t *section,
                                uint32_t count)
{
    bool offline = model->state == ROCK_GUI_DASHBOARD_STATE_OFFLINE;
    char detail[192];
    pc_compose_detail(detail, sizeof(detail), section->reason,
                      model->state == ROCK_GUI_DASHBOARD_STATE_READY ? NULL : model->diagnostic);

    if (!model->has_snapshot) {
        if (offline) {
            pc_show_state_card("Офлайн", ROCK_COLOR_MUTED, ROCK_ICON_WIFI, ROCK_COLOR_MUTED,
                               "Нет связи с RockServer",
                               "Метрики ПК недоступны офлайн • данные ещё не получены");
        } else if (model->state == ROCK_GUI_DASHBOARD_STATE_LOADING) {
            pc_show_state_card("Загрузка", ROCK_COLOR_WARN, ROCK_ICON_BOLT, ROCK_COLOR_WARN,
                               "Загрузка", "Ожидание метрик ПК с RockServer");
        } else {
            pc_show_state_card("Недоступно", ROCK_COLOR_ERROR, ROCK_ICON_CROSS,
                               ROCK_COLOR_ERROR, "Метрики ПК недоступны",
                               detail[0] ? detail : "Данные ПК ещё не получены с RockServer");
        }
        return;
    }

    if (gui_pc_reason_is_not_configured(section->reason)) {
        pc_show_state_card(offline ? "Офлайн" : "Не настроено",
                           offline ? ROCK_COLOR_MUTED : ROCK_COLOR_WARN,
                           ROCK_ICON_BOLT, ROCK_COLOR_WARN, "ПК не настроен",
                           "В RockServer не выбраны датчики ПК (Glances)");
    } else if (offline) {
        if (detail[0]) {
            char with_offline[256];
            snprintf(with_offline, sizeof(with_offline), "Нет связи с RockServer • %s", detail);
            pc_show_state_card("Офлайн", ROCK_COLOR_MUTED, ROCK_ICON_WIFI, ROCK_COLOR_MUTED,
                               "Метрики ПК недоступны", with_offline);
        } else {
            pc_show_state_card("Офлайн", ROCK_COLOR_MUTED, ROCK_ICON_WIFI, ROCK_COLOR_MUTED,
                               "Метрики ПК недоступны",
                               "Нет связи с RockServer • данные не получены");
        }
    } else if (section->status == ROCK_GUI_DASHBOARD_SECTION_STALE) {
        pc_show_state_card("Устарело", ROCK_COLOR_WARN, ROCK_ICON_BOLT, ROCK_COLOR_WARN,
                           "Нет актуальных метрик ПК",
                           detail[0] ? detail : "Данные ПК устарели и недоступны");
    } else if (count == 0 && !section->reason[0]) {
        pc_show_state_card("Пусто", ROCK_COLOR_MUTED, ROCK_ICON_CROSS, ROCK_COLOR_MUTED,
                           "Нет метрик ПК", "В RockServer не настроены карточки ПК");
    } else {
        pc_show_state_card("Недоступно", ROCK_COLOR_ERROR, ROCK_ICON_CROSS,
                           ROCK_COLOR_ERROR, "Метрики ПК недоступны",
                           detail[0] ? detail : "Метрики ПК не получены");
    }
}

void gui_pc_apply_state(const rock_gui_dashboard_model_t *state)
{
    if (!s_pc.view) return;
    if (!state) {
        pc_show_state_card("Загрузка", ROCK_COLOR_WARN, ROCK_ICON_BOLT, ROCK_COLOR_WARN,
                           "Загрузка", "Ожидание метрик ПК с RockServer");
        return;
    }
    const rock_gui_dashboard_sensor_section_t *section = &state->pc;
    uint32_t count = section->item_count;
    if (count > ROCK_GUI_DASHBOARD_MAX_ITEMS) count = ROCK_GUI_DASHBOARD_MAX_ITEMS;
    bool content = state->has_snapshot && count > 0 &&
                   section->status != ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE;
    if (content) {
        pc_apply_content(state, section, count);
    } else {
        pc_apply_no_content(state, section, count);
    }
}
