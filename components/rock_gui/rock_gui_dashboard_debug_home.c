// DASH-07 diagnostic Home fixtures for reproducible golden screenshots.
// Triggered only by CMD:UI:DASH:HOME_* through rock_gui_dashboard_debug.c; it
// builds the same bounded model shape as the DASH-01 contract (mixed HA and
// Yandex Smart Home cards with provenance) and publishes via the normal debug
// path. Home renders only cards with has_value + OK quality + FRESH freshness,
// so PARTIAL/FILTERED hide degraded cards, STALE collapses to the explicit
// "no current sensors" state, and MAX keeps eight fresh cards for the 4x2
// stress layout. Normal runtime never allocates or calls this code.

#include "rock_gui_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

static void put(char *dst, size_t cap, const char *src)
{
    if (!cap) return;
    if (!src) src = "";
    size_t len = strlen(src);
    if (len >= cap) len = cap - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static void home_init_model(rock_gui_dashboard_model_t *m, rock_gui_dashboard_state_t state,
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
    m->weather.status = ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE;
    m->weather.forecast_status = ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE;
    m->pc.status = ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE;
    m->home.status = ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE;
}

static void home_clear_section(rock_gui_dashboard_model_t *m,
                               rock_gui_dashboard_section_status_t status,
                               const char *updated_at, const char *reason)
{
    rock_gui_dashboard_sensor_section_t *s = &m->home;
    s->status = status;
    put(s->updated_at, sizeof(s->updated_at), updated_at);
    put(s->reason, sizeof(s->reason), reason);
    s->item_count = 0;
}

static void home_set_card(rock_gui_dashboard_model_t *m, uint32_t index,
                          const char *id, const char *label,
                          bool has_value, double value, const char *unit,
                          rock_gui_dashboard_quality_t quality,
                          rock_gui_dashboard_freshness_t freshness,
                          rock_gui_dashboard_source_t source,
                          const char *source_label, const char *group_label)
{
    rock_gui_dashboard_card_t *card = &m->home.items[index];
    memset(card, 0, sizeof(*card));
    put(card->id, sizeof(card->id), id);
    put(card->label, sizeof(card->label), label);
    put(card->unit, sizeof(card->unit), unit);
    put(card->source_label, sizeof(card->source_label), source_label);
    put(card->group_label, sizeof(card->group_label), group_label);
    card->source = source;
    card->has_value = has_value;
    card->value = has_value ? value : 0.0;
    card->quality = quality;
    card->freshness = freshness;
    m->home.item_count = index + 1;
}

static void add_ha(rock_gui_dashboard_model_t *m, uint32_t index, const char *id,
                   const char *label, double value, const char *unit,
                   rock_gui_dashboard_quality_t quality,
                   rock_gui_dashboard_freshness_t freshness)
{
    bool has_value = quality == ROCK_GUI_DASHBOARD_QUALITY_OK &&
                     freshness != ROCK_GUI_DASHBOARD_FRESHNESS_UNAVAILABLE;
    home_set_card(m, index, id, label, has_value, value, unit, quality, freshness,
                  ROCK_GUI_DASHBOARD_SOURCE_HOME_ASSISTANT, "Home Assistant", "");
}

static void add_yandex(rock_gui_dashboard_model_t *m, uint32_t index, const char *id,
                       const char *label, double value, const char *unit,
                       rock_gui_dashboard_quality_t quality,
                       rock_gui_dashboard_freshness_t freshness,
                       const char *group_label)
{
    bool has_value = quality == ROCK_GUI_DASHBOARD_QUALITY_OK &&
                     freshness != ROCK_GUI_DASHBOARD_FRESHNESS_UNAVAILABLE;
    home_set_card(m, index, id, label, has_value, value, unit, quality, freshness,
                  ROCK_GUI_DASHBOARD_SOURCE_YANDEX_SMART_HOME, "Яндекс Дом", group_label);
}

static void fill_home_mixed(rock_gui_dashboard_model_t *m,
                            rock_gui_dashboard_section_status_t status,
                            rock_gui_dashboard_freshness_t freshness,
                            const char *updated_at, const char *reason)
{
    home_clear_section(m, status, updated_at, reason);
    add_ha(m, 0, "home_assistant.00000000000000000000000000000001.aaaaaaaaaaaaaaaa",
           "Living room temperature", 21.5, "\xC2\xB0" "C",
           ROCK_GUI_DASHBOARD_QUALITY_OK, freshness);
    add_ha(m, 1, "home_assistant.00000000000000000000000000000002.bbbbbbbbbbbbbbbb",
           "Living room humidity", 48.0, "%",
           ROCK_GUI_DASHBOARD_QUALITY_OK, freshness);
    add_ha(m, 2, "home_assistant.00000000000000000000000000000003.cccccccccccccccc",
           "Освещённость", 1240.0, "lx",
           ROCK_GUI_DASHBOARD_QUALITY_OK, freshness);
    add_yandex(m, 3, "yandex_smart_home.fa0a6fbf3b23dbae", "Температура", 21.2,
               "\xC2\xB0" "C", ROCK_GUI_DASHBOARD_QUALITY_OK, freshness, "Гостиная");
    add_yandex(m, 4, "yandex_smart_home.1a2b3c4d5e6f7081", "Влажность", 52.0, "%",
               ROCK_GUI_DASHBOARD_QUALITY_OK, freshness, "Кухня");
    add_yandex(m, 5, "yandex_smart_home.2b3c4d5e6f708192", "Освещённость", 120.0, "lx",
               ROCK_GUI_DASHBOARD_QUALITY_OK, freshness, "Спальня");
}

static void fill_home_ha_only(rock_gui_dashboard_model_t *m)
{
    home_clear_section(m, ROCK_GUI_DASHBOARD_SECTION_FRESH, "2026-11-12T12:55:00Z", "");
    add_ha(m, 0, "home_assistant.00000000000000000000000000000011.aaaaaaaaaaaaaaaa",
           "Living room temperature", 21.5, "\xC2\xB0" "C",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    add_ha(m, 1, "home_assistant.00000000000000000000000000000012.bbbbbbbbbbbbbbbb",
           "Living room humidity", 48.0, "%",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    add_ha(m, 2, "home_assistant.00000000000000000000000000000013.cccccccccccccccc",
           "Освещённость", 1240.0, "lx",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    add_ha(m, 3, "home_assistant.00000000000000000000000000000014.dddddddddddddddd",
           "CO2", 512.0, "ppm",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    add_ha(m, 4, "home_assistant.00000000000000000000000000000015.eeeeeeeeeeeeeeee",
           "Температура на улице", 4.2, "\xC2\xB0" "C",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    add_ha(m, 5, "home_assistant.00000000000000000000000000000016.ffffffffffffffff",
           "Влажность в ванной", 61.0, "%",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    // Empty source_label exercises the enum-based fallback during rendering.
    m->home.items[5].source_label[0] = '\0';
}

static void fill_home_yandex_only(rock_gui_dashboard_model_t *m)
{
    home_clear_section(m, ROCK_GUI_DASHBOARD_SECTION_FRESH, "2026-11-12T12:55:00Z", "");
    add_yandex(m, 0, "yandex_smart_home.fa0a6fbf3b23dbae", "Температура", 21.2,
               "\xC2\xB0" "C", ROCK_GUI_DASHBOARD_QUALITY_OK,
               ROCK_GUI_DASHBOARD_FRESHNESS_FRESH, "Гостиная");
    add_yandex(m, 1, "yandex_smart_home.1a2b3c4d5e6f7081", "Влажность", 52.0, "%",
               ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH, "Кухня");
    add_yandex(m, 2, "yandex_smart_home.2b3c4d5e6f708192", "Освещённость", 120.0, "lx",
               ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH, "Спальня");
    add_yandex(m, 3, "yandex_smart_home.3c4d5e6f708192a3", "Температура", 23.4,
               "\xC2\xB0" "C", ROCK_GUI_DASHBOARD_QUALITY_OK,
               ROCK_GUI_DASHBOARD_FRESHNESS_FRESH, "Детская");
    add_yandex(m, 4, "yandex_smart_home.4d5e6f708192a3b4", "Влажность", 45.0, "%",
               ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH, "Прихожая");
    add_yandex(m, 5, "yandex_smart_home.5e6f708192a3b4c5", "Освещённость", 85.0, "lx",
               ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH, "Кабинет");
    // Empty source_label exercises the enum-based fallback during rendering.
    m->home.items[5].source_label[0] = '\0';
}

// Six fresh cards plus hidden stale/unknown/unavailable cards in an 8-item
// snapshot: only the six fresh cards are shown, laid out as a complete 3x2
// grid by visible count (no holes left by the filtered items).
static void fill_home_filtered(rock_gui_dashboard_model_t *m)
{
    home_clear_section(m, ROCK_GUI_DASHBOARD_SECTION_FRESH, "2026-11-12T12:55:00Z",
                       "partial_data");
    add_ha(m, 0, "home_assistant.00000000000000000000000000000001.aaaaaaaaaaaaaaaa",
           "Living room temperature", 21.5, "\xC2\xB0" "C",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    add_ha(m, 1, "home_assistant.00000000000000000000000000000002.bbbbbbbbbbbbbbbb",
           "Living room humidity", 48.0, "%",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    add_yandex(m, 2, "yandex_smart_home.fa0a6fbf3b23dbae", "Температура", 21.2,
               "\xC2\xB0" "C", ROCK_GUI_DASHBOARD_QUALITY_OK,
               ROCK_GUI_DASHBOARD_FRESHNESS_FRESH, "Гостиная");
    add_yandex(m, 3, "yandex_smart_home.1a2b3c4d5e6f7081", "Освещённость", 120.0, "lx",
               ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_STALE, "Спальня");
    add_ha(m, 4, "home_assistant.00000000000000000000000000000003.cccccccccccccccc",
           "Освещённость", 1240.0, "lx",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    add_yandex(m, 5, "yandex_smart_home.2b3c4d5e6f708192", "Освещённость", 0.0, "lx",
               ROCK_GUI_DASHBOARD_QUALITY_UNKNOWN,
               ROCK_GUI_DASHBOARD_FRESHNESS_UNAVAILABLE, "Кухня");
    add_yandex(m, 6, "yandex_smart_home.3c4d5e6f708192a3", "Влажность", 52.0, "%",
               ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH, "Кухня");
    add_ha(m, 7, "home_assistant.00000000000000000000000000000014.dddddddddddddddd",
           "CO2", 512.0, "ppm",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
}

static void fill_home_partial(rock_gui_dashboard_model_t *m)
{
    home_clear_section(m, ROCK_GUI_DASHBOARD_SECTION_FRESH, "2026-11-12T12:55:00Z",
                       "partial_data");
    add_ha(m, 0, "home_assistant.00000000000000000000000000000001.aaaaaaaaaaaaaaaa",
           "Living room temperature", 21.5, "\xC2\xB0" "C",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    add_ha(m, 1, "home_assistant.00000000000000000000000000000002.bbbbbbbbbbbbbbbb",
           "Living room humidity", 48.0, "%",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_STALE);
    add_yandex(m, 2, "yandex_smart_home.fa0a6fbf3b23dbae", "Температура", 21.2,
               "\xC2\xB0" "C", ROCK_GUI_DASHBOARD_QUALITY_OK,
               ROCK_GUI_DASHBOARD_FRESHNESS_FRESH, "Гостиная");
    add_yandex(m, 3, "yandex_smart_home.1a2b3c4d5e6f7081", "Освещённость", 0.0, "lx",
               ROCK_GUI_DASHBOARD_QUALITY_UNKNOWN,
               ROCK_GUI_DASHBOARD_FRESHNESS_UNAVAILABLE, "Кухня");
    add_ha(m, 4, "home_assistant.00000000000000000000000000000005.eeeeeeeeeeeeeeee",
           "Датчик протечки", 0.0, "",
           ROCK_GUI_DASHBOARD_QUALITY_UNAVAILABLE,
           ROCK_GUI_DASHBOARD_FRESHNESS_UNAVAILABLE);
    add_yandex(m, 5, "yandex_smart_home.2b3c4d5e6f708192", "Влажность", 52.0, "%",
               ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_STALE, "Кухня");
}

static void fill_home_stale(rock_gui_dashboard_model_t *m)
{
    home_clear_section(m, ROCK_GUI_DASHBOARD_SECTION_STALE, "2026-11-12T11:00:00Z",
                       "stale_observation");
    add_ha(m, 0, "home_assistant.00000000000000000000000000000001.aaaaaaaaaaaaaaaa",
           "Living room temperature", 21.5, "\xC2\xB0" "C",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_STALE);
    add_ha(m, 1, "home_assistant.00000000000000000000000000000002.bbbbbbbbbbbbbbbb",
           "Living room humidity", 48.0, "%",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_STALE);
    add_yandex(m, 2, "yandex_smart_home.fa0a6fbf3b23dbae", "Температура", 21.2,
               "\xC2\xB0" "C", ROCK_GUI_DASHBOARD_QUALITY_OK,
               ROCK_GUI_DASHBOARD_FRESHNESS_STALE, "Гостиная");
    add_yandex(m, 3, "yandex_smart_home.1a2b3c4d5e6f7081", "Влажность", 52.0, "%",
               ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_STALE, "Кухня");
}

static void fill_home_max(rock_gui_dashboard_model_t *m)
{
    home_clear_section(m, ROCK_GUI_DASHBOARD_SECTION_FRESH,
                       "2026-11-12T12:55:00.123456+03:00", "");
    add_ha(m, 0, "home_assistant.00000000000000000000000000000021.aaaaaaaaaaaaaaaa",
           "Living room temperature sensor with an extremely long descriptive stress label "
           "0123456789 stress", 99999.9, "\xC2\xB0" "C",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    add_yandex(m, 1, "yandex_smart_home.fa0a6fbf3b23dbae",
               "Температура в гостиной с очень длинной стресс-подписью для проверки обрезки",
               -12345.6, "\xC2\xB0" "C-longstress16",
               ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH,
               "Гостиная с очень длинным названием комнаты для проверки обрезки");
    add_ha(m, 2, "home_assistant.00000000000000000000000000000023.cccccccccccccccc",
           "Living room humidity", 48.25, "%",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    add_yandex(m, 3, "yandex_smart_home.1a2b3c4d5e6f7081", "Влажность", 52.5, "%",
               ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH, "Кухня");
    add_ha(m, 4, "home_assistant.00000000000000000000000000000025.eeeeeeeeeeeeeeee",
           "Total energy counter stress value", 999999999.0, "kWh-long-stress",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    add_yandex(m, 5, "yandex_smart_home.2b3c4d5e6f708192", "Освещённость", 0.25, "lx",
               ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH, "Спальня");
    add_ha(m, 6, "home_assistant.00000000000000000000000000000027.aaaaaaaaaaaaaaaa",
           "Air quality index", 12345.67, "ppm",
           ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    add_yandex(m, 7, "yandex_smart_home.3c4d5e6f708192a3",
               "Температура (максимальное значение стресс-подписи)", 65.4,
               "\xC2\xB0" "C", ROCK_GUI_DASHBOARD_QUALITY_OK,
               ROCK_GUI_DASHBOARD_FRESHNESS_FRESH, "Детская");
}

bool gui_dashboard_debug_apply_home(rock_gui_dashboard_model_t *m, const char *name)
{
    if (!m || !name || !name[0]) return false;

    if (strcmp(name, "HOME_MIXED") == 0 || strcmp(name, "HOME_POPULATED") == 0 ||
        strcmp(name, "HOME_FULL") == 0) {
        home_init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_home_mixed(m, ROCK_GUI_DASHBOARD_SECTION_FRESH,
                        ROCK_GUI_DASHBOARD_FRESHNESS_FRESH, "2026-11-12T12:55:00Z", "");
    } else if (strcmp(name, "HOME_HA_ONLY") == 0) {
        home_init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_home_ha_only(m);
    } else if (strcmp(name, "HOME_YANDEX_ONLY") == 0) {
        home_init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_home_yandex_only(m);
    } else if (strcmp(name, "HOME_PARTIAL") == 0) {
        home_init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_home_partial(m);
    } else if (strcmp(name, "HOME_FILTERED") == 0) {
        home_init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_home_filtered(m);
    } else if (strcmp(name, "HOME_STALE") == 0) {
        home_init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_home_stale(m);
    } else if (strcmp(name, "HOME_UNAVAILABLE") == 0) {
        home_init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        home_clear_section(m, ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE, "",
                           "home_assistant_not_connected");
    } else if (strcmp(name, "HOME_RECONNECT") == 0) {
        home_init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        home_clear_section(m, ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE, "",
                           "yandex_reconnect_required");
    } else if (strcmp(name, "HOME_EMPTY") == 0) {
        home_init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        home_clear_section(m, ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE, "", "no_home_sensors");
    } else if (strcmp(name, "HOME_EMPTY_PLAIN") == 0) {
        home_init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        home_clear_section(m, ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE, "", "");
    } else if (strcmp(name, "HOME_OFFLINE") == 0) {
        home_init_model(m, ROCK_GUI_DASHBOARD_STATE_OFFLINE, true);
        fill_home_mixed(m, ROCK_GUI_DASHBOARD_SECTION_FRESH,
                        ROCK_GUI_DASHBOARD_FRESHNESS_FRESH, "2026-11-12T12:55:00Z", "");
    } else if (strcmp(name, "HOME_OFFLINE_STALE") == 0) {
        home_init_model(m, ROCK_GUI_DASHBOARD_STATE_OFFLINE, true);
        fill_home_stale(m);
    } else if (strcmp(name, "HOME_OFFLINE_EMPTY") == 0) {
        home_init_model(m, ROCK_GUI_DASHBOARD_STATE_OFFLINE, false);
    } else if (strcmp(name, "HOME_LOADING") == 0) {
        home_init_model(m, ROCK_GUI_DASHBOARD_STATE_LOADING, false);
    } else if (strcmp(name, "HOME_MAX") == 0) {
        home_init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_home_max(m);
    } else {
        return false;
    }
    return true;
}
