// DASH-05/06/07 diagnostic fixture injection for reproducible golden screenshots.
// Triggered only by the serial command CMD:UI:DASH:<STATE>; it builds a bounded
// dashboard model in one lazily allocated PSRAM block and publishes it through
// the same rock_gui_update_dashboard() path as the Rust client. Weather fixtures
// live here; PC_* fixtures live in rock_gui_dashboard_debug_pc.c and HOME_*
// fixtures in rock_gui_dashboard_debug_home.c. Normal runtime never allocates or
// calls this code.

#include "rock_gui_internal.h"

#include "esp_heap_caps.h"
#include "esp_log.h"

#include <stdbool.h>
#include <string.h>

static const char *TAG = "rock-dash-debug";

static rock_gui_dashboard_model_t *s_debug_model = NULL;

static void put(char *dst, size_t cap, const char *src)
{
    if (!cap) return;
    if (!src) src = "";
    size_t len = strlen(src);
    if (len >= cap) len = cap - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static rock_gui_dashboard_model_t *debug_model(void)
{
    if (!s_debug_model) {
        s_debug_model = heap_caps_calloc(1, sizeof(*s_debug_model),
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_debug_model) ESP_LOGE(TAG, "debug model allocation failed");
    }
    return s_debug_model;
}

static void init_model(rock_gui_dashboard_model_t *m, rock_gui_dashboard_state_t state,
                       bool snapshot)
{
    memset(m, 0, sizeof(*m));
    m->state = state;
    m->has_snapshot = snapshot;
    m->has_etag = snapshot;
    m->content_revision = snapshot ? 1u : 0u;
    m->server_revision = snapshot ? 1u : 0u;
    put(m->etag, sizeof(m->etag),
        "sha256:0000000000000000000000000000000000000000000000000000000000000000");
    m->snapshot_version = snapshot ? 1u : 0u;
    put(m->generated_at, sizeof(m->generated_at), "2026-11-12T13:00:00Z");
    m->received_at_ms = snapshot ? 1762952400000ULL : 0ULL;
    m->confirmed_at_ms = snapshot ? 1762952400000ULL : 0ULL;
    m->pc.status = ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE;
    m->home.status = ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE;
}

static void fill_units(rock_gui_dashboard_weather_t *w)
{
    put(w->units_temperature, sizeof(w->units_temperature), "\xC2\xB0" "C");
    put(w->units_humidity, sizeof(w->units_humidity), "%");
    put(w->units_wind_speed, sizeof(w->units_wind_speed), "km/h");
    put(w->units_precipitation, sizeof(w->units_precipitation), "mm");
}

static void fill_forecast_period(rock_gui_dashboard_weather_t *w, uint32_t index,
                                 const char *datetime, const char *condition, double high,
                                 double low, double precipitation)
{
    rock_gui_dashboard_forecast_t *p = &w->forecast[index];
    put(p->datetime, sizeof(p->datetime), datetime);
    put(p->condition, sizeof(p->condition), condition);
    p->has_temperature = true;
    p->temperature = high;
    p->has_templow = true;
    p->templow = low;
    p->has_precipitation = true;
    p->precipitation = precipitation;
}

static void fill_weather_fresh(rock_gui_dashboard_weather_t *w)
{
    fill_units(w);
    w->status = ROCK_GUI_DASHBOARD_SECTION_FRESH;
    put(w->updated_at, sizeof(w->updated_at), "2026-11-12T12:55:00Z");
    w->forecast_status = ROCK_GUI_DASHBOARD_SECTION_FRESH;
    w->has_current = true;
    put(w->current_condition, sizeof(w->current_condition), "cloudy");
    put(w->current_observed_at, sizeof(w->current_observed_at), "2026-11-12T12:55:00Z");
    w->has_current_temperature = true;
    w->current_temperature = 1.9;
    w->has_current_humidity = true;
    w->current_humidity = 95.0;
    w->has_current_wind_speed = true;
    w->current_wind_speed = 20.2;
    w->forecast_count = 3;
    fill_forecast_period(w, 0, "2026-11-13T00:00:00Z", "rainy", 2.5, -0.5, 3.25);
    fill_forecast_period(w, 1, "2026-11-14T00:00:00Z", "partlycloudy", 4.1, -1.2, 0.0);
    fill_forecast_period(w, 2, "2026-11-15T00:00:00Z", "snowy", -2.0, -6.5, 1.8);
}

static void fill_weather_unavailable(rock_gui_dashboard_weather_t *w, const char *reason)
{
    w->status = ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE;
    w->forecast_status = ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE;
    put(w->reason, sizeof(w->reason), reason);
    w->has_current = false;
    w->forecast_count = 0;
}

static void fill_weather_max(rock_gui_dashboard_weather_t *w)
{
    const char *max_token =
        "partlycloudy-extreme-layout-stress-unknown-token-0123456789abcde";
    const char *max_reason =
        "unknown_reason_code_for_layout_stress_testing_0123456789abcdefgh";
    const char *max_time = "2026-11-12T12:55:00.123456+03:00";

    fill_units(w);
    w->status = ROCK_GUI_DASHBOARD_SECTION_FRESH;
    put(w->updated_at, sizeof(w->updated_at), max_time);
    put(w->reason, sizeof(w->reason), max_reason);
    w->forecast_status = ROCK_GUI_DASHBOARD_SECTION_FRESH;
    w->has_current = true;
    put(w->current_condition, sizeof(w->current_condition), max_token);
    put(w->current_observed_at, sizeof(w->current_observed_at), max_time);
    w->has_current_temperature = true;
    w->current_temperature = 12345.6;
    w->has_current_humidity = true;
    w->current_humidity = 100.0;
    w->has_current_wind_speed = true;
    w->current_wind_speed = 12345.6;
    w->forecast_count = 3;
    fill_forecast_period(w, 0, "2026-11-13T00:00:00.123456+03:00", max_token, 12345.6, -12345.6, 123.45);
    fill_forecast_period(w, 1, "2026-11-14T00:00:00.123456+03:00", max_token, 12345.6, -12345.6, 123.45);
    fill_forecast_period(w, 2, "2026-11-15T00:00:00.123456+03:00", max_token, 12345.6, -12345.6, 123.45);
}

bool gui_dashboard_debug_apply(const char *name)
{
    if (!name || !name[0]) return false;
    rock_gui_dashboard_model_t *m = debug_model();
    if (!m) return false;

    if (strcmp(name, "FRESH") == 0) {
        init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_weather_fresh(&m->weather);
    } else if (strcmp(name, "STALE") == 0) {
        init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_weather_fresh(&m->weather);
        m->weather.status = ROCK_GUI_DASHBOARD_SECTION_STALE;
        m->weather.forecast_status = ROCK_GUI_DASHBOARD_SECTION_STALE;
        put(m->weather.reason, sizeof(m->weather.reason), "stale_observation");
        put(m->weather.updated_at, sizeof(m->weather.updated_at), "2026-11-12T11:00:00Z");
        put(m->weather.current_observed_at, sizeof(m->weather.current_observed_at),
            "2026-11-12T11:00:00Z");
    } else if (strcmp(name, "UNAVAILABLE") == 0) {
        init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_weather_unavailable(&m->weather, "home_assistant_not_connected");
    } else if (strcmp(name, "EMPTY") == 0) {
        init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_weather_unavailable(&m->weather, "not_configured");
    } else if (strcmp(name, "OFFLINE") == 0) {
        init_model(m, ROCK_GUI_DASHBOARD_STATE_OFFLINE, true);
        fill_weather_fresh(&m->weather);
    } else if (strcmp(name, "LOADING") == 0) {
        init_model(m, ROCK_GUI_DASHBOARD_STATE_LOADING, false);
    } else if (strcmp(name, "PARTIAL") == 0) {
        init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_weather_fresh(&m->weather);
        m->weather.forecast_status = ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE;
        m->weather.forecast_count = 0;
        memset(m->weather.forecast, 0, sizeof(m->weather.forecast));
    } else if (strcmp(name, "FORECAST_STALE") == 0) {
        init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_weather_fresh(&m->weather);
        m->weather.forecast_status = ROCK_GUI_DASHBOARD_SECTION_STALE;
        put(m->weather.reason, sizeof(m->weather.reason), "forecast_stale");
    } else if (strcmp(name, "MAX") == 0) {
        init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_weather_max(&m->weather);
    } else if (strncmp(name, "PC_", 3) == 0) {
        if (!gui_dashboard_debug_apply_pc(m, name)) {
            ESP_LOGW(TAG, "unknown dashboard debug fixture '%s'", name);
            return false;
        }
    } else if (strncmp(name, "HOME_", 5) == 0) {
        if (!gui_dashboard_debug_apply_home(m, name)) {
            ESP_LOGW(TAG, "unknown dashboard debug fixture '%s'", name);
            return false;
        }
    } else {
        ESP_LOGW(TAG, "unknown dashboard debug fixture '%s'", name);
        return false;
    }

    ESP_LOGI(TAG,
             "dashboard fixture '%s' state=%d weather=%d forecast=%d current=%d pc=%d items=%u "
             "home=%d home_items=%u",
             name, (int)m->state, (int)m->weather.status, (int)m->weather.forecast_status,
             (int)m->weather.has_current, (int)m->pc.status, (unsigned)m->pc.item_count,
             (int)m->home.status, (unsigned)m->home.item_count);
    return gui_dashboard_debug_publish(m);
}
