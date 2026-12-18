// DASH-06 diagnostic PC fixtures for reproducible golden screenshots.
// Triggered only by CMD:UI:DASH:PC_* through rock_gui_dashboard_debug.c; it
// builds the same bounded model shape as the DASH-01 contract and publishes via
// the normal debug path. Normal runtime never allocates or calls this code.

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

static void pc_init_model(rock_gui_dashboard_model_t *m, rock_gui_dashboard_state_t state,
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

static void pc_clear_section(rock_gui_dashboard_model_t *m,
                              rock_gui_dashboard_section_status_t status,
                              const char *updated_at, const char *reason)
{
    rock_gui_dashboard_sensor_section_t *s = &m->pc;
    s->status = status;
    put(s->updated_at, sizeof(s->updated_at), updated_at);
    put(s->reason, sizeof(s->reason), reason);
    s->item_count = 0;
}

static void pc_set_card(rock_gui_dashboard_model_t *m, uint32_t index,
                        const char *id, const char *label,
                        bool has_value, double value, const char *unit,
                        rock_gui_dashboard_quality_t quality,
                        rock_gui_dashboard_freshness_t freshness)
{
    rock_gui_dashboard_card_t *card = &m->pc.items[index];
    memset(card, 0, sizeof(*card));
    put(card->id, sizeof(card->id), id);
    put(card->label, sizeof(card->label), label);
    put(card->unit, sizeof(card->unit), unit);
    put(card->source_label, sizeof(card->source_label), "Home Assistant");
    put(card->group_label, sizeof(card->group_label), "PC");
    card->source = ROCK_GUI_DASHBOARD_SOURCE_HOME_ASSISTANT;
    card->has_value = has_value;
    card->value = has_value ? value : 0.0;
    card->quality = quality;
    card->freshness = freshness;
    m->pc.item_count = index + 1;
}

typedef struct {
    const char *id;
    const char *label;
    double value;
    const char *unit;
} pc_default_card_t;

static const pc_default_card_t s_default_cards[6] = {
    { "pc.cpu_usage", "CPU", 17.4, "%" },
    { "pc.cpu_temperature", "CPU temp", 45.2, "\xC2\xB0" "C" },
    { "pc.gpu_temperature", "GPU temp", 46.0, "\xC2\xB0" "C" },
    { "pc.gpu_load", "GPU load", 12.5, "%" },
    { "pc.memory_usage", "Memory", 54.3, "%" },
    { "pc.disk_usage", "Disk", 61.2, "%" },
};

static void fill_pc_defaults(rock_gui_dashboard_model_t *m, rock_gui_dashboard_quality_t quality,
                             rock_gui_dashboard_freshness_t freshness)
{
    for (uint32_t i = 0; i < 6; i++) {
        const pc_default_card_t *spec = &s_default_cards[i];
        bool has_value = quality == ROCK_GUI_DASHBOARD_QUALITY_OK &&
                         freshness != ROCK_GUI_DASHBOARD_FRESHNESS_UNAVAILABLE;
        pc_set_card(m, i, spec->id, spec->label, has_value, spec->value, spec->unit,
                    quality, freshness);
    }
}

static void fill_pc_fresh(rock_gui_dashboard_model_t *m)
{
    pc_clear_section(m, ROCK_GUI_DASHBOARD_SECTION_FRESH, "2026-11-12T12:55:00Z", "");
    fill_pc_defaults(m, ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
}

static void fill_pc_stale(rock_gui_dashboard_model_t *m)
{
    pc_clear_section(m, ROCK_GUI_DASHBOARD_SECTION_STALE, "2026-11-12T11:00:00Z",
                     "stale_observation");
    fill_pc_defaults(m, ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_STALE);
}

static void fill_pc_unavailable(rock_gui_dashboard_model_t *m)
{
    pc_clear_section(m, ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE, "",
                     "home_assistant_not_connected");
    fill_pc_defaults(m, ROCK_GUI_DASHBOARD_QUALITY_UNAVAILABLE,
                     ROCK_GUI_DASHBOARD_FRESHNESS_UNAVAILABLE);
}

static void fill_pc_partial(rock_gui_dashboard_model_t *m)
{
    pc_clear_section(m, ROCK_GUI_DASHBOARD_SECTION_FRESH, "2026-11-12T12:55:00Z",
                     "partial_data");
    pc_set_card(m, 0, "pc.cpu_usage", "CPU", true, 17.4, "%",
                ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    pc_set_card(m, 1, "pc.cpu_temperature", "CPU temp", true, 45.2, "\xC2\xB0" "C",
                ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    pc_set_card(m, 2, "pc.gpu_temperature", "GPU temp", false, 0.0, "\xC2\xB0" "C",
                ROCK_GUI_DASHBOARD_QUALITY_UNKNOWN, ROCK_GUI_DASHBOARD_FRESHNESS_UNAVAILABLE);
    pc_set_card(m, 3, "pc.gpu_load", "GPU load", true, 9.8, "%",
                ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_STALE);
    pc_set_card(m, 4, "pc.memory_usage", "Memory", false, 0.0, "%",
                ROCK_GUI_DASHBOARD_QUALITY_UNAVAILABLE, ROCK_GUI_DASHBOARD_FRESHNESS_UNAVAILABLE);
    pc_set_card(m, 5, "pc.disk_usage", "Disk", true, 61.2, "%",
                ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
}

static void fill_pc_max(rock_gui_dashboard_model_t *m)
{
    pc_clear_section(m, ROCK_GUI_DASHBOARD_SECTION_FRESH,
                     "2026-11-12T12:55:00.123456+03:00", "");
    pc_set_card(m, 0, "pc.max_label_1",
                "CPU package temperature sensor maximum layout stress label 0123456789 "
                "abcdefghijklmnopqrstuvwxyz",
                true, 99999.9, "%", ROCK_GUI_DASHBOARD_QUALITY_OK,
                ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    pc_set_card(m, 1, "pc.max_label_2",
                "Very long custom metric label that must truncate cleanly within the card",
                true, -12345.6, "\xC2\xB0" "C-longstress16",
                ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    pc_set_card(m, 2, "pc.max_memory", "Memory", true, 12345.67, "MiB",
                ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    pc_set_card(m, 3, "pc.max_disk", "Disk", true, 0.25, "%",
                ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    pc_set_card(m, 4, "pc.max_counter", "Total bytes transferred", true, 999999999.0, "B",
                ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    pc_set_card(m, 5, "pc.max_gpu_load", "GPU load", true, 42.0, "%",
                ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    pc_set_card(m, 6, "pc.max_gpu_temp", "GPU temp", true, 78.5, "\xC2\xB0" "C",
                ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
    pc_set_card(m, 7, "pc.max_cpu_temp",
                "Температура процессора (максимальное значение стресс-подписи)",
                true, 65.4, "\xC2\xB0" "C",
                ROCK_GUI_DASHBOARD_QUALITY_OK, ROCK_GUI_DASHBOARD_FRESHNESS_FRESH);
}

bool gui_dashboard_debug_apply_pc(rock_gui_dashboard_model_t *m, const char *name)
{
    if (!m || !name || !name[0]) return false;

    if (strcmp(name, "PC_FULL") == 0 || strcmp(name, "PC_FRESH") == 0) {
        pc_init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_pc_fresh(m);
    } else if (strcmp(name, "PC_PARTIAL") == 0) {
        pc_init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_pc_partial(m);
    } else if (strcmp(name, "PC_STALE") == 0) {
        pc_init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_pc_stale(m);
    } else if (strcmp(name, "PC_UNAVAILABLE") == 0) {
        pc_init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_pc_unavailable(m);
    } else if (strcmp(name, "PC_OFFLINE") == 0) {
        pc_init_model(m, ROCK_GUI_DASHBOARD_STATE_OFFLINE, true);
        fill_pc_fresh(m);
    } else if (strcmp(name, "PC_EMPTY") == 0) {
        pc_init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        pc_clear_section(m, ROCK_GUI_DASHBOARD_SECTION_UNAVAILABLE, "",
                         "no_configured_sensors");
    } else if (strcmp(name, "PC_LOADING") == 0) {
        pc_init_model(m, ROCK_GUI_DASHBOARD_STATE_LOADING, false);
    } else if (strcmp(name, "PC_MAX") == 0) {
        pc_init_model(m, ROCK_GUI_DASHBOARD_STATE_READY, true);
        fill_pc_max(m);
    } else {
        return false;
    }
    return true;
}
