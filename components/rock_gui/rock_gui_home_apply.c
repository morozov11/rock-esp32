// DASH-07 Home screen state renderer: copies bounded model fields into the
// prebuilt LVGL widgets. No object creation, allocation or I/O happens here.
// The Home screen mirrors the web Yandex card and shows only actual readings:
// cards must have has_value, OK quality and FRESH per-card freshness. Stale,
// unavailable and unknown cards are hidden and do not occupy grid slots; the
// remaining cards are laid out by visible count. Cached fresh cards stay
// readable offline/transport-stale with explicit dimming and banners.

#include "rock_gui_home_view.h"
#include "rock_ui_tokens.h"
#include "rock_fonts.h"

#include <stdio.h>
#include <string.h>

#define HOME_SRC_PAD_X     4
#define HOME_SRC_DOT_W     6
#define HOME_SRC_DOT_GAP   4
#define HOME_SRC_CHROME_W  (2 * HOME_SRC_PAD_X + HOME_SRC_DOT_W + HOME_SRC_DOT_GAP)
#define HOME_SRC_ROW_GAP   5
#define HOME_SRC_GROUP_MIN 34

typedef enum {
    HOME_CARD_FRESH = 0,
    HOME_CARD_STALE,
    HOME_CARD_OFFLINE,
} home_card_state_t;

typedef struct {
    const char *status_text;
    lv_color_t status_color;
    lv_color_t label_color;
    lv_color_t value_color;
    lv_color_t border_color;
} home_card_style_t;

static void home_set_badge(const char *label, lv_color_t color)
{
    if (!s_home.state_lbl) return;
    lv_label_set_text(s_home.state_lbl, label);
    lv_obj_set_style_text_color(s_home.state_lbl, color, 0);
    if (s_home.state_dot) lv_obj_set_style_bg_color(s_home.state_dot, color, 0);
    if (s_home.state_badge) lv_obj_set_style_border_color(s_home.state_badge, color, 0);
}

static void home_set_banner(const char *text, lv_color_t text_color, lv_color_t border_color)
{
    if (!s_home.banner_lbl) return;
    lv_label_set_text(s_home.banner_lbl, text ? text : "");
    lv_obj_set_style_text_color(s_home.banner_lbl, text_color, 0);
    if (s_home.banner) lv_obj_set_style_border_color(s_home.banner, border_color, 0);
}

static void home_show_state_card(const char *badge, lv_color_t badge_color, const char *icon,
                                 lv_color_t icon_color, const char *title, const char *detail)
{
    home_set_badge(badge, badge_color);
    lv_label_set_text(s_home.state_icon_lbl, icon);
    lv_obj_set_style_text_color(s_home.state_icon_lbl, icon_color, 0);
    lv_label_set_text(s_home.state_title_lbl, title);
    lv_label_set_text(s_home.state_detail_lbl, detail);
    lv_obj_add_flag(s_home.body, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_home.state_card, LV_OBJ_FLAG_HIDDEN);
}

static void home_compose_detail(char *out, size_t cap, const char *reason, const char *diagnostic)
{
    const char *r = gui_home_reason_text(reason);
    const char *d = gui_home_reason_text(diagnostic);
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

static const char *home_reason_detail(const char *reason)
{
    const char *text = gui_home_reason_text(reason);
    return (text && text[0]) ? text : NULL;
}

// Lays out exactly the `count` visible cards. Slots at or above `count` are
// hidden so filtered cards never leave holes in the grid.
static void home_layout_cards(uint32_t count, int32_t *out_card_w)
{
    uint32_t cols = count <= 3 ? (count ? count : 1) : (count <= 6 ? 3 : 4);
    int32_t gap = count <= 6 ? 10 : 8;
    int32_t width = (HOME_CONTENT_W - (int32_t)(cols - 1) * gap) / (int32_t)cols;
    if (out_card_w) *out_card_w = width;

    for (uint32_t i = 0; i < ROCK_GUI_DASHBOARD_MAX_ITEMS; i++) {
        home_card_view_t *cv = &s_home.cards[i];
        if (i >= count) {
            lv_obj_add_flag(cv->card, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(cv->card, LV_OBJ_FLAG_HIDDEN);
        uint32_t row = i / cols;
        uint32_t col = i % cols;
        lv_obj_set_pos(cv->card, (int32_t)col * (width + gap),
                       (int32_t)row * (HOME_CARD_H + HOME_ROW_GAP));
        lv_obj_set_size(cv->card, width, HOME_CARD_H);
    }
}

// A Home card is actual only when it carries a finite formatted value with OK
// quality and FRESH per-card freshness. Section/transport state is handled
// separately so cached fresh cards can still be shown dimmed offline/stale.
static bool home_card_actual(const rock_gui_dashboard_card_t *card)
{
    char probe[32];
    return card && card->has_value &&
           card->quality == ROCK_GUI_DASHBOARD_QUALITY_OK &&
           card->freshness == ROCK_GUI_DASHBOARD_FRESHNESS_FRESH &&
           gui_home_format_number(card->value, probe, sizeof(probe));
}

static uint32_t home_collect_actual(const rock_gui_dashboard_sensor_section_t *section,
                                    uint32_t count,
                                    const rock_gui_dashboard_card_t **out)
{
    uint32_t visible = 0;
    for (uint32_t i = 0; i < count && visible < ROCK_GUI_DASHBOARD_MAX_ITEMS; i++) {
        if (home_card_actual(&section->items[i])) out[visible++] = &section->items[i];
    }
    return visible;
}

static home_card_state_t home_card_display_state(bool offline, bool transport_stale)
{
    if (offline) return HOME_CARD_OFFLINE;
    if (transport_stale) return HOME_CARD_STALE;
    return HOME_CARD_FRESH;
}

static home_card_style_t home_card_style(home_card_state_t state)
{
    home_card_style_t style = {
        .status_text = "Актуально",
        .status_color = ROCK_COLOR_GREEN,
        .label_color = ROCK_COLOR_FG,
        .value_color = ROCK_COLOR_FG,
        .border_color = ROCK_COLOR_BORDER_SUBTLE,
    };
    switch (state) {
        case HOME_CARD_STALE:
            style.status_text = "Устарело";
            style.status_color = ROCK_COLOR_WARN;
            style.label_color = ROCK_COLOR_MUTED;
            style.value_color = ROCK_COLOR_MUTED;
            style.border_color = ROCK_COLOR_WARN;
            break;
        case HOME_CARD_OFFLINE:
            style.status_text = "Офлайн";
            style.status_color = ROCK_COLOR_MUTED;
            style.label_color = ROCK_COLOR_MUTED;
            style.value_color = ROCK_COLOR_MUTED;
            style.border_color = ROCK_COLOR_BORDER_SUBTLE;
            break;
        case HOME_CARD_FRESH:
        default:
            break;
    }
    return style;
}

static int32_t home_measure_text(const char *text, const lv_font_t *font)
{
    lv_point_t size = { .x = 0, .y = 0 };
    lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x < 0 ? 0 : size.x;
}

static int32_t home_measure_unit(const char *unit, int32_t max_width)
{
    int32_t width = home_measure_text(unit, &font_inter_14);
    if (width < 8) width = 8;
    if (width > max_width) width = max_width;
    return width;
}

static lv_color_t home_source_color(rock_gui_dashboard_source_t source)
{
    switch (source) {
        case ROCK_GUI_DASHBOARD_SOURCE_HOME_ASSISTANT:
            return ROCK_COLOR_GREEN;
        case ROCK_GUI_DASHBOARD_SOURCE_YANDEX_SMART_HOME:
            return ROCK_COLOR_ACCENT;
        default:
            return ROCK_COLOR_MUTED;
    }
}

static void home_apply_source(home_card_view_t *cv, const rock_gui_dashboard_card_t *card,
                              int32_t inner_w)
{
    const char *label = gui_home_source_label(card);
    lv_color_t color = home_source_color(card->source);
    bool has_group = card->group_label[0] != '\0';

    int32_t max_pill_w = inner_w;
    if (has_group && inner_w > HOME_SRC_ROW_GAP + HOME_SRC_GROUP_MIN + 40) {
        max_pill_w = inner_w - HOME_SRC_ROW_GAP - HOME_SRC_GROUP_MIN;
    }
    int32_t max_src_w = max_pill_w - HOME_SRC_CHROME_W;
    if (max_src_w < 12) max_src_w = 12;

    int32_t src_w = home_measure_text(label, &font_inter_14);
    if (src_w > max_src_w) src_w = max_src_w;
    if (src_w < 8) src_w = 8;
    int32_t pill_w = src_w + HOME_SRC_CHROME_W;
    if (pill_w > inner_w) pill_w = inner_w;

    lv_label_set_text(cv->source_lbl, label);
    lv_obj_set_style_text_color(cv->source_lbl, color, 0);
    lv_obj_set_width(cv->source_lbl, src_w);
    lv_obj_set_style_bg_color(cv->source_dot, color, 0);
    lv_obj_set_width(cv->source_pill, pill_w);
    lv_obj_set_width(cv->source_row, inner_w);

    if (has_group) {
        int32_t group_w = inner_w - pill_w - HOME_SRC_ROW_GAP;
        if (group_w < 8) group_w = 8;
        lv_label_set_text(cv->group_lbl, card->group_label);
        lv_obj_set_width(cv->group_lbl, group_w);
        lv_obj_remove_flag(cv->group_lbl, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_label_set_text(cv->group_lbl, "");
        lv_obj_add_flag(cv->group_lbl, LV_OBJ_FLAG_HIDDEN);
    }
}

static void home_apply_card(home_card_view_t *cv, const rock_gui_dashboard_card_t *card,
                            int32_t card_w, bool offline, bool transport_stale)
{
    const int32_t inner_w = card_w - 2 * (HOME_CARD_PAD_X + HOME_CARD_BORDER);
    char num[32];
    home_card_state_t state = home_card_display_state(offline, transport_stale);
    home_card_style_t style = home_card_style(state);
    if (!gui_home_format_number(card->value, num, sizeof(num))) {
        snprintf(num, sizeof(num), "—");
    }
    bool show_unit = card->unit[0] != '\0';

    lv_obj_set_style_border_color(cv->card, style.border_color, 0);
    lv_obj_set_width(cv->label_lbl, inner_w);
    lv_label_set_text(cv->label_lbl, card->label[0] ? card->label : "—");
    lv_obj_set_style_text_color(cv->label_lbl, style.label_color, 0);

    lv_label_set_text(cv->value_lbl, num);
    lv_obj_set_style_text_color(cv->value_lbl, style.value_color, 0);
    const lv_font_t *value_font = strlen(num) > 6 ? &font_inter_18 : &font_inter_24;
    lv_obj_set_style_text_font(cv->value_lbl, value_font, 0);
    lv_obj_set_width(cv->value_row, inner_w);

    if (show_unit) {
        int32_t unit_w = home_measure_unit(card->unit, inner_w / 2);
        int32_t value_w = inner_w - unit_w - 4;
        // Prefer keeping the full numeric value readable: if the measured
        // number needs more room, shrink (and dot-truncate) the unit instead.
        int32_t value_text_w = home_measure_text(num, value_font) + 2;
        if (value_w < value_text_w && value_text_w + 4 + 16 <= inner_w) {
            unit_w = inner_w - 4 - value_text_w;
            if (unit_w < 16) unit_w = 16;
            value_w = inner_w - unit_w - 4;
        }
        if (value_w < 24) value_w = 24;
        lv_obj_set_width(cv->value_lbl, value_w);
        lv_obj_set_width(cv->unit_lbl, unit_w);
        lv_label_set_text(cv->unit_lbl, card->unit);
        lv_obj_remove_flag(cv->unit_lbl, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_set_width(cv->value_lbl, inner_w);
        lv_obj_add_flag(cv->unit_lbl, LV_OBJ_FLAG_HIDDEN);
    }

    lv_obj_set_width(cv->status_row, inner_w);
    lv_obj_set_width(cv->status_lbl, inner_w - 12);
    lv_obj_set_style_bg_color(cv->status_dot, style.status_color, 0);
    lv_label_set_text(cv->status_lbl, style.status_text);
    lv_obj_set_style_text_color(cv->status_lbl, style.status_color, 0);

    home_apply_source(cv, card, inner_w);
}

static void home_apply_fresh_banner(const rock_gui_dashboard_sensor_section_t *section,
                                    uint32_t count)
{
    char ts[32];
    char buf[160];
    if (gui_home_format_timestamp(section->updated_at, ts, sizeof(ts))) {
        snprintf(buf, sizeof(buf), "Обновлено: %s • датчиков: %u", ts, (unsigned)count);
    } else {
        snprintf(buf, sizeof(buf), "Актуально • датчиков: %u", (unsigned)count);
    }
    home_set_banner(buf, ROCK_COLOR_MUTED, ROCK_COLOR_BORDER_SUBTLE);
}

static void home_apply_degraded_banner(const char *prefix, const char *fallback,
                                       const char *reason)
{
    char buf[192];
    const char *detail = home_reason_detail(reason);
    snprintf(buf, sizeof(buf), "%s • %s", prefix, detail ? detail : fallback);
    home_set_banner(buf, ROCK_COLOR_WARN, ROCK_COLOR_WARN);
}

static void home_apply_content(const rock_gui_dashboard_model_t *model,
                               const rock_gui_dashboard_sensor_section_t *section,
                               const rock_gui_dashboard_card_t *const *cards,
                               uint32_t count)
{
    bool offline = model->state == ROCK_GUI_DASHBOARD_STATE_OFFLINE;
    bool transport_stale = !offline && model->state != ROCK_GUI_DASHBOARD_STATE_READY;

    lv_obj_remove_flag(s_home.body, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_home.state_card, LV_OBJ_FLAG_HIDDEN);

    if (offline) {
        home_set_badge("Офлайн", ROCK_COLOR_MUTED);
        home_set_banner("Офлайн • показан сохранённый кэш", ROCK_COLOR_MUTED,
                        ROCK_COLOR_BORDER_SUBTLE);
    } else if (transport_stale) {
        home_set_badge("Устарело", ROCK_COLOR_WARN);
        home_apply_degraded_banner("Устарело", "данные неактуальны", section->reason);
    } else {
        // Hidden degraded cards are not shown, so a Ready snapshot with at least
        // one visible fresh card stays "Актуально" rather than "Частично".
        home_set_badge("Актуально", ROCK_COLOR_GREEN);
        home_apply_fresh_banner(section, count);
    }

    int32_t card_w = 249;
    home_layout_cards(count, &card_w);
    for (uint32_t i = 0; i < count; i++) {
        home_apply_card(&s_home.cards[i], cards[i], card_w, offline, transport_stale);
    }
}

static void home_apply_no_content(const rock_gui_dashboard_model_t *model,
                                  const rock_gui_dashboard_sensor_section_t *section,
                                  uint32_t count)
{
    bool offline = model->state == ROCK_GUI_DASHBOARD_STATE_OFFLINE;
    bool transport_stale = !offline && model->state != ROCK_GUI_DASHBOARD_STATE_READY;
    char detail[192];
    home_compose_detail(detail, sizeof(detail), section->reason,
                        model->state == ROCK_GUI_DASHBOARD_STATE_READY ? NULL : model->diagnostic);

    if (!model->has_snapshot) {
        if (offline) {
            home_show_state_card("Офлайн", ROCK_COLOR_MUTED, ROCK_ICON_WIFI, ROCK_COLOR_MUTED,
                                 "Нет связи с RockServer",
                                 "Датчики дома недоступны офлайн • данные ещё не получены");
        } else if (model->state == ROCK_GUI_DASHBOARD_STATE_LOADING) {
            home_show_state_card("Загрузка", ROCK_COLOR_WARN, ROCK_ICON_BOLT, ROCK_COLOR_WARN,
                                 "Загрузка", "Ожидание датчиков умного дома с RockServer");
        } else {
            home_show_state_card("Недоступно", ROCK_COLOR_ERROR, ROCK_ICON_CROSS,
                                 ROCK_COLOR_ERROR, "Датчики дома недоступны",
                                 detail[0] ? detail : "Данные умного дома ещё не получены с RockServer");
        }
        return;
    }

    if (gui_home_reason_is_not_configured(section->reason)) {
        home_show_state_card(offline ? "Офлайн" : "Не настроено",
                             offline ? ROCK_COLOR_MUTED : ROCK_COLOR_WARN,
                             ROCK_ICON_BOLT, ROCK_COLOR_WARN, "Датчики дома не настроены",
                             "В RockServer не выбраны датчики Home Assistant или Яндекс Дом");
    } else if (offline) {
        char with_offline[256];
        if (detail[0]) {
            snprintf(with_offline, sizeof(with_offline), "Нет связи с RockServer • %s", detail);
        } else {
            snprintf(with_offline, sizeof(with_offline), "Нет связи с RockServer • %s",
                     count > 0 ? "актуальных данных нет" : "данные не получены");
        }
        home_show_state_card("Офлайн", ROCK_COLOR_MUTED, ROCK_ICON_WIFI, ROCK_COLOR_MUTED,
                             count > 0 ? "Нет актуальных датчиков дома"
                                       : "Датчики дома недоступны",
                             with_offline);
    } else if (section->status == ROCK_GUI_DASHBOARD_SECTION_STALE || transport_stale) {
        home_show_state_card("Устарело", ROCK_COLOR_WARN, ROCK_ICON_BOLT, ROCK_COLOR_WARN,
                             "Нет актуальных датчиков дома",
                             detail[0] ? detail : "Данные умного дома устарели и недоступны");
    } else if (count == 0 && !section->reason[0]) {
        home_show_state_card("Пусто", ROCK_COLOR_MUTED, ROCK_ICON_CROSS, ROCK_COLOR_MUTED,
                             "Нет датчиков дома",
                             "В RockServer не добавлены датчики умного дома");
    } else if (count > 0) {
        // The snapshot had cards, but every card was stale/unavailable/unknown
        // and was filtered out; never show old or fabricated values as current.
        home_show_state_card("Недоступно", ROCK_COLOR_ERROR, ROCK_ICON_CROSS, ROCK_COLOR_ERROR,
                             "Нет актуальных датчиков дома",
                             detail[0] ? detail : "Актуальные датчики умного дома не получены");
    } else {
        home_show_state_card("Недоступно", ROCK_COLOR_ERROR, ROCK_ICON_CROSS,
                             ROCK_COLOR_ERROR, "Датчики дома недоступны",
                             detail[0] ? detail : "Датчики умного дома не получены");
    }
}

void gui_home_apply_state(const rock_gui_dashboard_model_t *state)
{
    if (!s_home.view) return;
    if (!state) {
        home_show_state_card("Загрузка", ROCK_COLOR_WARN, ROCK_ICON_BOLT, ROCK_COLOR_WARN,
                             "Загрузка", "Ожидание датчиков умного дома с RockServer");
        return;
    }
    const rock_gui_dashboard_sensor_section_t *section = &state->home;
    uint32_t count = section->item_count;
    if (count > ROCK_GUI_DASHBOARD_MAX_ITEMS) count = ROCK_GUI_DASHBOARD_MAX_ITEMS;
    const rock_gui_dashboard_card_t *visible[ROCK_GUI_DASHBOARD_MAX_ITEMS];
    uint32_t visible_count = 0;
    if (state->has_snapshot) visible_count = home_collect_actual(section, count, visible);
    bool content = state->has_snapshot && visible_count > 0 &&
                   section->status != ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE;
    if (content) {
        home_apply_content(state, section, visible, visible_count);
    } else {
        home_apply_no_content(state, section, count);
    }
}
