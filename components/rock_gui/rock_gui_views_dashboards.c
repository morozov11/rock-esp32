// Placeholder Weather, PC and Home tabs introduced by DASH-04. They reserve
// the final shell geometry (content above the persistent player bar) and show
// an explicit unavailable/waiting state until the data client and real screens
// land in DASH-05..07. No network or blocking work happens here.

#include "rock_gui_internal.h"
#include "rock_ui_tokens.h"
#include "rock_fonts.h"

// Keep placeholder content clear of the persistent player bar above the tab
// bar. Screen coordinates: header 0..40, content starts at 40, player bar at
// ROCK_TRANSPORT_Y (345).
#define DASH_SIDE_PAD             ROCK_SPACE_XL
#define DASH_TOP_PAD              ROCK_SPACE_LG
#define DASH_BOTTOM_CLEARANCE     ROCK_SPACE_LG
#define DASH_CONTENT_HEIGHT       (ROCK_TRANSPORT_Y - ROCK_HEADER_HEIGHT - DASH_TOP_PAD - DASH_BOTTOM_CLEARANCE)
#define DASH_HEADER_HEIGHT        40
#define DASH_HEADER_GAP           10

_Static_assert(DASH_CONTENT_HEIGHT > DASH_HEADER_HEIGHT + DASH_HEADER_GAP,
               "placeholder content must fit above the persistent player bar");

typedef struct {
    lv_obj_t *view;
    lv_obj_t *state_dot;
    lv_obj_t *state_lbl;
} dash_view_refs_t;

static dash_view_refs_t s_weather;
static dash_view_refs_t s_pc;
static dash_view_refs_t s_home;

static lv_obj_t *dash_container(lv_obj_t *parent)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    return obj;
}

static void dash_build_view(dash_view_refs_t *refs, lv_obj_t *parent,
                            const char *title, const char *subtitle,
                            const char *message)
{
    lv_obj_t *view = dash_container(parent);
    lv_obj_set_size(view, 800, ROCK_CONTENT_HEIGHT);
    lv_obj_set_pos(view, 0, 0);
    lv_obj_add_flag(view, LV_OBJ_FLAG_HIDDEN);
    refs->view = view;

    lv_obj_t *content = dash_container(view);
    lv_obj_set_size(content, 768, DASH_CONTENT_HEIGHT);
    lv_obj_set_pos(content, DASH_SIDE_PAD, DASH_TOP_PAD);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(content, DASH_HEADER_GAP, 0);

    // Header: screen title + section subtitle + explicit placeholder badge.
    lv_obj_t *header = dash_container(content);
    lv_obj_set_size(header, 768, DASH_HEADER_HEIGHT);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(header, 12, 0);

    lv_obj_t *title_lbl = lv_label_create(header);
    lv_label_set_text(title_lbl, title);
    lv_obj_set_style_text_font(title_lbl, &font_inter_24, 0);
    lv_obj_set_style_text_color(title_lbl, ROCK_COLOR_FG, 0);

    lv_obj_t *sub_lbl = lv_label_create(header);
    lv_label_set_text(sub_lbl, subtitle);
    lv_obj_set_style_text_font(sub_lbl, &font_inter_14, 0);
    lv_obj_set_style_text_color(sub_lbl, ROCK_COLOR_MUTED, 0);
    lv_obj_set_flex_grow(sub_lbl, 1);

    lv_obj_t *badge = lv_obj_create(header);
    lv_obj_remove_style_all(badge);
    lv_obj_remove_flag(badge, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(badge, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(badge, 136, 32);
    lv_obj_set_style_bg_color(badge, ROCK_COLOR_PANEL_2, 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(badge, ROCK_COLOR_WARN, 0);
    lv_obj_set_style_border_width(badge, 1, 0);
    lv_obj_set_style_radius(badge, 16, 0);
    lv_obj_set_flex_flow(badge, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(badge, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(badge, 7, 0);

    lv_obj_t *dot = lv_obj_create(badge);
    lv_obj_remove_style_all(dot);
    lv_obj_set_size(dot, 8, 8);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, ROCK_COLOR_WARN, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    refs->state_dot = dot;

    lv_obj_t *state_lbl = lv_label_create(badge);
    lv_label_set_text(state_lbl, "Недоступно");
    lv_obj_set_style_text_font(state_lbl, &font_inter_14, 0);
    lv_obj_set_style_text_color(state_lbl, ROCK_COLOR_WARN, 0);
    refs->state_lbl = state_lbl;

    // Placeholder card: unavailable/loading copy, no fake measurements.
    lv_obj_t *card = lv_obj_create(content);
    lv_obj_remove_style_all(card);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_width(card, lv_pct(100));
    lv_obj_set_flex_grow(card, 1);
    lv_obj_set_style_bg_color(card, ROCK_COLOR_PANEL, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, ROCK_COLOR_BORDER_SUBTLE, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, ROCK_RADIUS_PANEL, 0);
    lv_obj_set_style_pad_all(card, 20, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(card, 10, 0);

    lv_obj_t *icon_circle = lv_obj_create(card);
    lv_obj_remove_style_all(icon_circle);
    lv_obj_remove_flag(icon_circle, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(icon_circle, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(icon_circle, 56, 56);
    lv_obj_set_style_radius(icon_circle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(icon_circle, ROCK_COLOR_PANEL_2, 0);
    lv_obj_set_style_bg_opa(icon_circle, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(icon_circle, ROCK_COLOR_BORDER, 0);
    lv_obj_set_style_border_width(icon_circle, 1, 0);

    lv_obj_t *icon_lbl = lv_label_create(icon_circle);
    lv_label_set_text(icon_lbl, ROCK_ICON_BOLT);
    lv_obj_set_style_text_font(icon_lbl, &font_inter_24, 0);
    lv_obj_set_style_text_color(icon_lbl, ROCK_COLOR_WARN, 0);
    lv_obj_center(icon_lbl);

    lv_obj_t *waiting_lbl = lv_label_create(card);
    lv_label_set_text(waiting_lbl, "Ожидание данных");
    lv_obj_set_style_text_font(waiting_lbl, &font_inter_18, 0);
    lv_obj_set_style_text_color(waiting_lbl, ROCK_COLOR_FG, 0);

    lv_obj_t *detail_lbl = lv_label_create(card);
    lv_label_set_text(detail_lbl, message);
    lv_label_set_long_mode(detail_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(detail_lbl, 680);
    lv_obj_set_style_text_align(detail_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(detail_lbl, &font_inter_14, 0);
    lv_obj_set_style_text_color(detail_lbl, ROCK_COLOR_MUTED, 0);
}

void gui_weather_build(lv_obj_t *parent)
{
    dash_build_view(&s_weather, parent, "Погода", "Текущие условия и прогноз",
                    "Экран-заглушка. Текущие условия и краткий прогноз появятся "
                    "после подключения источника погоды на RockServer.");
}

void gui_weather_show(void)
{
    if (s_weather.view) lv_obj_remove_flag(s_weather.view, LV_OBJ_FLAG_HIDDEN);
}

void gui_weather_hide(void)
{
    if (s_weather.view) lv_obj_add_flag(s_weather.view, LV_OBJ_FLAG_HIDDEN);
}

void gui_pc_build(lv_obj_t *parent)
{
    dash_build_view(&s_pc, parent, "ПК", "Метрики компьютера",
                    "Экран-заглушка. Процессор, память, температуры и диски "
                    "появятся после подключения данных компьютера на RockServer.");
}

void gui_pc_show(void)
{
    if (s_pc.view) lv_obj_remove_flag(s_pc.view, LV_OBJ_FLAG_HIDDEN);
}

void gui_pc_hide(void)
{
    if (s_pc.view) lv_obj_add_flag(s_pc.view, LV_OBJ_FLAG_HIDDEN);
}

void gui_home_build(lv_obj_t *parent)
{
    dash_build_view(&s_home, parent, "Дом", "Датчики умного дома",
                    "Экран-заглушка. Датчики Home Assistant и Яндекс Дом "
                    "появятся после подключения данных умного дома на RockServer.");
}

void gui_home_show(void)
{
    if (s_home.view) lv_obj_remove_flag(s_home.view, LV_OBJ_FLAG_HIDDEN);
}

void gui_home_hide(void)
{
    if (s_home.view) lv_obj_add_flag(s_home.view, LV_OBJ_FLAG_HIDDEN);
}

static void dash_apply_state(dash_view_refs_t *refs, rock_gui_dashboard_state_t state)
{
    if (!refs->state_lbl) return;
    const char *label;
    lv_color_t color;
    switch (state) {
        case ROCK_GUI_DASHBOARD_STATE_LOADING:
            label = "Загрузка";
            color = ROCK_COLOR_WARN;
            break;
        case ROCK_GUI_DASHBOARD_STATE_READY:
            label = "Готово";
            color = ROCK_COLOR_GREEN;
            break;
        case ROCK_GUI_DASHBOARD_STATE_STALE:
            label = "Устарело";
            color = ROCK_COLOR_WARN;
            break;
        case ROCK_GUI_DASHBOARD_STATE_OFFLINE:
            label = "Офлайн";
            color = ROCK_COLOR_MUTED;
            break;
        case ROCK_GUI_DASHBOARD_STATE_UNAVAILABLE:
        default:
            label = "Недоступно";
            color = ROCK_COLOR_ERROR;
            break;
    }
    lv_label_set_text(refs->state_lbl, label);
    lv_obj_set_style_text_color(refs->state_lbl, color, 0);
    if (refs->state_dot) lv_obj_set_style_bg_color(refs->state_dot, color, 0);
}

void gui_dashboard_views_apply_state(const rock_gui_dashboard_model_t *state)
{
    if (!state) return;
    static bool s_have_state = false;
    static rock_gui_dashboard_state_t s_last_state = ROCK_GUI_DASHBOARD_STATE_LOADING;
    if (s_have_state && s_last_state == state->state) return;
    s_have_state = true;
    s_last_state = state->state;
    dash_apply_state(&s_weather, state->state);
    dash_apply_state(&s_pc, state->state);
    dash_apply_state(&s_home, state->state);
}
