// DASH-05 Weather screen state renderer: copies bounded model fields into the
// prebuilt LVGL widgets. No object creation, allocation or I/O happens here;
// stale/unavailable/offline data is always visibly labeled and never rendered
// as current.

#include "rock_gui_weather_view.h"
#include "rock_ui_tokens.h"
#include "rock_fonts.h"

#include <stdio.h>
#include <string.h>

static void wx_set_badge(const char *label, lv_color_t color)
{
    if (!s_weather.state_lbl) return;
    lv_label_set_text(s_weather.state_lbl, label);
    lv_obj_set_style_text_color(s_weather.state_lbl, color, 0);
    if (s_weather.state_dot) lv_obj_set_style_bg_color(s_weather.state_dot, color, 0);
    if (s_weather.state_badge) lv_obj_set_style_border_color(s_weather.state_badge, color, 0);
}

static const char *wx_icon_glyph(weather_icon_kind_t kind)
{
    switch (kind) {
        case WEATHER_ICON_SUNNY: return ROCK_ICON_WEATHER_SUN;
        case WEATHER_ICON_NIGHT: return ROCK_ICON_WEATHER_MOON;
        case WEATHER_ICON_PARTLY: return ROCK_ICON_WEATHER_CLOUD_SUN;
        case WEATHER_ICON_CLOUDY: return ROCK_ICON_WEATHER_CLOUD;
        case WEATHER_ICON_FOG: return ROCK_ICON_WEATHER_FOG;
        case WEATHER_ICON_RAIN: return ROCK_ICON_WEATHER_RAIN;
        case WEATHER_ICON_SNOW: return ROCK_ICON_WEATHER_SNOW;
        case WEATHER_ICON_THUNDER: return ROCK_ICON_WEATHER_THUNDER;
        case WEATHER_ICON_WIND: return ROCK_ICON_WEATHER_WIND;
        case WEATHER_ICON_UNKNOWN:
        default: return "?";
    }
}

static lv_color_t wx_icon_color(weather_icon_kind_t kind)
{
    switch (kind) {
        case WEATHER_ICON_SUNNY:
        case WEATHER_ICON_NIGHT:
        case WEATHER_ICON_PARTLY:
        case WEATHER_ICON_THUNDER: return ROCK_COLOR_WARN;
        case WEATHER_ICON_RAIN: return ROCK_COLOR_ACCENT;
        case WEATHER_ICON_SNOW: return ROCK_COLOR_WHITE;
        case WEATHER_ICON_CLOUDY:
        case WEATHER_ICON_FOG:
        case WEATHER_ICON_WIND:
        case WEATHER_ICON_UNKNOWN:
        default: return ROCK_COLOR_MUTED;
    }
}

static void wx_show_state_card(const char *badge, lv_color_t badge_color, const char *icon,
                               lv_color_t icon_color, const char *title, const char *detail)
{
    wx_set_badge(badge, badge_color);
    lv_label_set_text(s_weather.state_icon_lbl, icon);
    lv_obj_set_style_text_color(s_weather.state_icon_lbl, icon_color, 0);
    lv_label_set_text(s_weather.state_title_lbl, title);
    lv_label_set_text(s_weather.state_detail_lbl, detail);
    lv_obj_add_flag(s_weather.body, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_weather.state_card, LV_OBJ_FLAG_HIDDEN);
}

static void wx_compose_detail(char *out, size_t cap, const char *reason, const char *diagnostic)
{
    const char *r = gui_weather_reason_text(reason);
    const char *d = gui_weather_reason_text(diagnostic);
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

static void wx_set_time_line(lv_obj_t *lbl, const char *prefix, const char *iso, bool hide_if_empty)
{
    if (!iso || !iso[0]) {
        if (hide_if_empty) {
            lv_obj_add_flag(lbl, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_label_set_text_fmt(lbl, "%s: —", prefix);
            lv_obj_remove_flag(lbl, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }
    char ts[32];
    gui_weather_format_timestamp(iso, false, ts, sizeof(ts));
    lv_label_set_text_fmt(lbl, "%s: %s", prefix, ts);
    lv_obj_remove_flag(lbl, LV_OBJ_FLAG_HIDDEN);
}

static void wx_apply_reason_line(const char *reason, const char *fallback)
{
    const char *text = gui_weather_reason_text(reason);
    if (!text && fallback) text = gui_weather_reason_text(fallback);
    if (!text || !text[0]) {
        lv_obj_add_flag(s_weather.cur_reason_lbl, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_label_set_text_fmt(s_weather.cur_reason_lbl, "Причина: %s", text);
    lv_obj_remove_flag(s_weather.cur_reason_lbl, LV_OBJ_FLAG_HIDDEN);
}

static void wx_apply_current(const rock_gui_dashboard_model_t *model)
{
    const rock_gui_dashboard_weather_t *w = &model->weather;
    bool offline = model->state == ROCK_GUI_DASHBOARD_STATE_OFFLINE;
    bool fresh = model->state == ROCK_GUI_DASHBOARD_STATE_READY &&
                 w->status == ROCK_GUI_DASHBOARD_SECTION_FRESH;
    lv_color_t value_color = fresh ? ROCK_COLOR_FG : ROCK_COLOR_MUTED;

    if (fresh) {
        wx_set_badge("Актуально", ROCK_COLOR_GREEN);
        lv_obj_add_flag(s_weather.cur_banner, LV_OBJ_FLAG_HIDDEN);
    } else {
        const char *banner;
        if (offline) {
            wx_set_badge("Офлайн", ROCK_COLOR_MUTED);
            banner = "Офлайн • показан сохранённый кэш";
        } else {
            wx_set_badge("Устарело", ROCK_COLOR_WARN);
            banner = "Устарело • данные неактуальны";
        }
        lv_label_set_text(s_weather.cur_banner_lbl, banner);
        lv_obj_set_style_text_color(s_weather.cur_banner_lbl, ROCK_COLOR_WARN, 0);
        lv_obj_set_style_border_color(s_weather.cur_banner, ROCK_COLOR_WARN, 0);
        lv_obj_remove_flag(s_weather.cur_banner, LV_OBJ_FLAG_HIDDEN);
    }

    const char *cond_label = NULL;
    weather_icon_kind_t kind = gui_weather_condition_lookup(w->current_condition, &cond_label);
    lv_label_set_text(s_weather.cur_icon_lbl, wx_icon_glyph(kind));
    lv_obj_set_style_text_color(s_weather.cur_icon_lbl,
                                fresh ? wx_icon_color(kind) : ROCK_COLOR_MUTED, 0);
    lv_label_set_text(s_weather.cur_cond_lbl, cond_label ? cond_label : "Нет данных");
    lv_obj_set_style_text_color(s_weather.cur_cond_lbl, value_color, 0);

    char buf[128];
    if (w->has_current_temperature) {
        gui_weather_format_measure(w->current_temperature, w->units_temperature, 1,
                                   buf, sizeof(buf));
    } else {
        snprintf(buf, sizeof(buf), "—");
    }
    lv_label_set_text(s_weather.cur_temp_lbl, buf);
    lv_obj_set_style_text_color(s_weather.cur_temp_lbl, value_color, 0);

    if (w->has_current_humidity) {
        gui_weather_format_measure(w->current_humidity, w->units_humidity, 1, buf, sizeof(buf));
    } else {
        snprintf(buf, sizeof(buf), "—");
    }
    lv_label_set_text(s_weather.cur_hum_lbl, buf);
    lv_obj_set_style_text_color(s_weather.cur_hum_lbl, value_color, 0);

    if (w->has_current_wind_speed) {
        gui_weather_format_measure(w->current_wind_speed, w->units_wind_speed, 1,
                                   buf, sizeof(buf));
    } else {
        snprintf(buf, sizeof(buf), "—");
    }
    lv_label_set_text(s_weather.cur_wind_lbl, buf);
    lv_obj_set_style_text_color(s_weather.cur_wind_lbl, value_color, 0);

    wx_set_time_line(s_weather.cur_observed_lbl, "Наблюдение",
                     w->current_observed_at, false);
    wx_set_time_line(s_weather.cur_updated_lbl, "Обновлено", w->updated_at, true);
    const char *fallback = model->state == ROCK_GUI_DASHBOARD_STATE_READY
                               ? NULL : model->diagnostic;
    wx_apply_reason_line(w->reason, fallback);
}

static void wx_apply_forecast_rows(const rock_gui_dashboard_model_t *model, uint32_t count,
                                   bool offline, bool fc_stale)
{
    const rock_gui_dashboard_weather_t *w = &model->weather;
    lv_obj_remove_flag(s_weather.fc_rows, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_weather.fc_empty, LV_OBJ_FLAG_HIDDEN);

    if (offline) {
        lv_label_set_text(s_weather.fc_status_lbl, "Офлайн");
        lv_obj_set_style_text_color(s_weather.fc_status_lbl, ROCK_COLOR_MUTED, 0);
    } else if (fc_stale) {
        lv_label_set_text(s_weather.fc_status_lbl, "Устарел");
        lv_obj_set_style_text_color(s_weather.fc_status_lbl, ROCK_COLOR_WARN, 0);
    } else {
        char status[24];
        snprintf(status, sizeof(status), "%u дн.", (unsigned)count);
        lv_label_set_text(s_weather.fc_status_lbl, status);
        lv_obj_set_style_text_color(s_weather.fc_status_lbl, ROCK_COLOR_MUTED, 0);
    }

    bool row_stale = fc_stale || offline;
    lv_color_t primary = row_stale ? ROCK_COLOR_MUTED : ROCK_COLOR_FG;
    for (size_t i = 0; i < ROCK_GUI_DASHBOARD_MAX_FORECAST; i++) {
        weather_row_t *row = &s_weather.fc_row[i];
        if (i >= count) {
            lv_obj_add_flag(row->row, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(row->row, LV_OBJ_FLAG_HIDDEN);
        const rock_gui_dashboard_forecast_t *period = &w->forecast[i];
        char buf[160];
        char ts[32];

        gui_weather_format_timestamp(period->datetime, true, ts, sizeof(ts));
        lv_label_set_text(row->date_lbl, ts);
        lv_obj_set_style_text_color(row->date_lbl, primary, 0);

        const char *cond_label = NULL;
        weather_icon_kind_t kind = gui_weather_condition_lookup(period->condition, &cond_label);
        lv_label_set_text(row->icon_lbl, wx_icon_glyph(kind));
        lv_obj_set_style_text_color(row->icon_lbl,
                                    row_stale ? ROCK_COLOR_MUTED : wx_icon_color(kind), 0);
        lv_label_set_text(row->cond_lbl, cond_label ? cond_label : "Нет данных");
        lv_obj_set_style_text_color(row->cond_lbl, primary, 0);

        if (period->has_temperature) {
            gui_weather_format_measure(period->temperature, w->units_temperature, 1,
                                       buf, sizeof(buf));
        } else {
            snprintf(buf, sizeof(buf), "—");
        }
        lv_label_set_text(row->hi_lbl, buf);
        lv_obj_set_style_text_color(row->hi_lbl, primary, 0);

        if (period->has_templow) {
            gui_weather_format_measure(period->templow, w->units_temperature, 1,
                                       buf, sizeof(buf));
        } else {
            snprintf(buf, sizeof(buf), "—");
        }
        lv_label_set_text(row->lo_lbl, buf);
        lv_obj_set_style_text_color(row->lo_lbl, ROCK_COLOR_MUTED, 0);

        char precip[96];
        if (period->has_precipitation) {
            gui_weather_format_measure(period->precipitation, w->units_precipitation, 2,
                                       precip, sizeof(precip));
        } else {
            snprintf(precip, sizeof(precip), "—");
        }
        snprintf(buf, sizeof(buf), "Осадки: %s", precip);
        lv_label_set_text(row->precip_lbl, buf);
        lv_obj_set_style_text_color(row->precip_lbl, ROCK_COLOR_MUTED, 0);
    }
}

static void wx_apply_forecast_empty(const char *status, lv_color_t status_color,
                                    const char *title, lv_color_t title_color,
                                    const char *detail)
{
    lv_obj_add_flag(s_weather.fc_rows, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_weather.fc_empty, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_weather.fc_status_lbl, status);
    lv_obj_set_style_text_color(s_weather.fc_status_lbl, status_color, 0);
    lv_label_set_text(s_weather.fc_empty_title, title);
    lv_obj_set_style_text_color(s_weather.fc_empty_title, title_color, 0);
    lv_label_set_text(s_weather.fc_empty_detail, detail);
}

static void wx_apply_forecast(const rock_gui_dashboard_model_t *model)
{
    const rock_gui_dashboard_weather_t *w = &model->weather;
    bool offline = model->state == ROCK_GUI_DASHBOARD_STATE_OFFLINE;
    bool fc_stale = model->state != ROCK_GUI_DASHBOARD_STATE_READY ||
                    w->forecast_status == ROCK_GUI_DASHBOARD_SECTION_STALE;
    bool fc_unavailable = w->forecast_status == ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE;
    uint32_t count = w->forecast_count;
    if (count > ROCK_GUI_DASHBOARD_MAX_FORECAST) count = ROCK_GUI_DASHBOARD_MAX_FORECAST;
    bool has_rows = !fc_unavailable && count > 0;

    if (has_rows) {
        wx_apply_forecast_rows(model, count, offline, fc_stale);
        return;
    }
    if (offline) {
        wx_apply_forecast_empty("Офлайн", ROCK_COLOR_MUTED,
                                "Прогноз недоступен", ROCK_COLOR_MUTED,
                                "Сохранённый прогноз отсутствует");
    } else if (fc_unavailable) {
        wx_apply_forecast_empty("Недоступен", ROCK_COLOR_ERROR,
                                "Прогноз недоступен", ROCK_COLOR_ERROR,
                                "Данные прогноза не получены");
    } else if (fc_stale) {
        wx_apply_forecast_empty("Устарел", ROCK_COLOR_WARN,
                                "Прогноз устарел", ROCK_COLOR_WARN,
                                "Данные прогноза устарели и не показаны");
    } else {
        wx_apply_forecast_empty("Недоступен", ROCK_COLOR_ERROR,
                                "Прогноз недоступен", ROCK_COLOR_ERROR,
                                "Данные прогноза отсутствуют");
    }
}

static void wx_apply_content(const rock_gui_dashboard_model_t *model)
{
    lv_obj_remove_flag(s_weather.body, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_weather.state_card, LV_OBJ_FLAG_HIDDEN);
    wx_apply_current(model);
    wx_apply_forecast(model);
}

static void wx_apply_no_content(const rock_gui_dashboard_model_t *model)
{
    const rock_gui_dashboard_weather_t *w = &model->weather;
    bool offline = model->state == ROCK_GUI_DASHBOARD_STATE_OFFLINE;
    char detail[192];
    wx_compose_detail(detail, sizeof(detail), w->reason,
                      model->state == ROCK_GUI_DASHBOARD_STATE_READY
                          ? NULL : model->diagnostic);

    if (!model->has_snapshot) {
        if (offline) {
            wx_show_state_card("Офлайн", ROCK_COLOR_MUTED, ROCK_ICON_WIFI, ROCK_COLOR_MUTED,
                               "Нет связи с RockServer",
                               "Погода недоступна офлайн • данные ещё не получены");
        } else if (model->state == ROCK_GUI_DASHBOARD_STATE_LOADING) {
            wx_show_state_card("Загрузка", ROCK_COLOR_WARN, ROCK_ICON_BOLT, ROCK_COLOR_WARN,
                               "Загрузка", "Ожидание данных погоды с RockServer");
        } else {
            wx_show_state_card("Недоступно", ROCK_COLOR_ERROR, ROCK_ICON_CROSS,
                               ROCK_COLOR_ERROR, "Погода недоступна",
                               detail[0] ? detail : "Данные погоды ещё не получены с RockServer");
        }
        return;
    }

    if (gui_weather_reason_is_not_configured(w->reason)) {
        wx_show_state_card(offline ? "Офлайн" : "Не настроено",
                           offline ? ROCK_COLOR_MUTED : ROCK_COLOR_WARN,
                           ROCK_ICON_BOLT, ROCK_COLOR_WARN, "Погода не настроена",
                           "В RockServer не выбрана погода Home Assistant");
    } else if (offline) {
        if (detail[0]) {
            char with_offline[256];
            snprintf(with_offline, sizeof(with_offline), "Нет связи с RockServer • %s", detail);
            wx_show_state_card("Офлайн", ROCK_COLOR_MUTED, ROCK_ICON_WIFI, ROCK_COLOR_MUTED,
                               "Погода недоступна", with_offline);
        } else {
            wx_show_state_card("Офлайн", ROCK_COLOR_MUTED, ROCK_ICON_WIFI, ROCK_COLOR_MUTED,
                               "Погода недоступна", "Нет связи с RockServer • данные не получены");
        }
    } else if (w->status == ROCK_GUI_DASHBOARD_SECTION_STALE) {
        wx_show_state_card("Устарело", ROCK_COLOR_WARN, ROCK_ICON_WEATHER_CLOUD,
                           ROCK_COLOR_MUTED, "Нет текущих данных",
                           detail[0] ? detail : "Текущие условия устарели и недоступны");
    } else if (gui_weather_reason_is_empty(w->reason)) {
        wx_show_state_card("Пусто", ROCK_COLOR_MUTED, ROCK_ICON_CROSS, ROCK_COLOR_MUTED,
                           "Нет данных о погоде",
                           detail[0] ? detail : "Погода Home Assistant не передаёт текущие условия");
    } else {
        wx_show_state_card("Недоступно", ROCK_COLOR_ERROR, ROCK_ICON_CROSS,
                           ROCK_COLOR_ERROR, "Погода недоступна",
                           detail[0] ? detail : "Текущие условия не получены");
    }
}

void gui_weather_apply_state(const rock_gui_dashboard_model_t *state)
{
    if (!s_weather.view) return;
    if (!state) {
        wx_show_state_card("Загрузка", ROCK_COLOR_WARN, ROCK_ICON_BOLT, ROCK_COLOR_WARN,
                           "Загрузка", "Ожидание данных погоды с RockServer");
        return;
    }
    const rock_gui_dashboard_weather_t *w = &state->weather;
    bool content = state->has_snapshot && w->has_current &&
                   w->status != ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE;
    if (content) {
        wx_apply_content(state);
    } else {
        wx_apply_no_content(state);
    }
}
