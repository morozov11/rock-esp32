// Public GUI action/state helpers: stale marker, serial triggers, view
// switching, presentation and diagnostics. Split out of rock_gui.c.

#include "rock_gui_state_internal.h"
#include "rock_gui_internal.h"
#include "rock_gui.h"
#include "rock_ui_tokens.h"

#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_heap_caps.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "rock-gui";

void rock_gui_mark_catalog_stale(void)
{
    if (!lvgl_port_lock(500)) return;
    gui_favourite_set_writable(false);

    // A session drop must not wipe the view state the user will return to
    // (query, results, scroll, accumulated pages): the rows are a display
    // cache, and a dead keyset cursor only degrades the next load-more into
    // the retry pill. Mark staleness for diagnostics and surface the drop
    // only when the catalog is on screen.
    s_catalog_stale = true;
    if (gui_active_view() == VIEW_CATALOG) {
        gui_overlay_set(GUI_OVERLAY_OFFLINE, "Связь с сервером потеряна", NULL, true);
    }

    lvgl_port_unlock();
}

void rock_gui_set_starting_station(const char *station_id)
{
    if (!lvgl_port_lock(500)) return;

    if (station_id) {
        strncpy(s_station_id, station_id, sizeof(s_station_id) - 1);
    }
    if (s_lbl_ticker) {
        lv_label_set_text(s_lbl_ticker, "Starting...");
    }
    if (s_ticker_dot) {
        lv_obj_set_style_bg_color(s_ticker_dot, ROCK_COLOR_WARN, 0);
    }
    s_playback_status = ROCK_GUI_PLAYBACK_BUFFERING;
    gui_now_playing_update_transport(s_playback_status, s_volume_level, s_volume_muted);

    lvgl_port_unlock();
}

void rock_gui_get_metrics(uint32_t *out_fps, size_t *out_free_heap)
{
    if (out_fps) *out_fps = s_fps;
    if (out_free_heap) *out_free_heap = esp_get_free_heap_size();
}

void rock_gui_present(const char *station_id, const char *title, const char *subtitle)
{
    if (!s_gui_active || !lvgl_port_lock(500)) return;
    bool status = title && (!strcmp(title, "PLAYING") || !strcmp(title, "PAUSED") ||
        !strcmp(title, "BUFFERING") || !strcmp(title, "STOPPED") ||
        !strcmp(title, "Starting...") || !strcmp(title, "PLAYBACK ERROR"));
    if (!status) {
        if (station_id && *station_id) {
            gui_now_playing_present(station_id, title, subtitle);
        } else if (subtitle && *subtitle) {
            gui_overlay_set(GUI_OVERLAY_EMPTY, title ? title : "", subtitle, true);
        } else if (s_lbl_ticker) lv_label_set_text(s_lbl_ticker, title ? title : "");
    }
    lvgl_port_unlock();
}

bool rock_gui_is_active(void)
{
    return s_gui_active;
}

void rock_gui_switch_view(int view_index)
{
    if (!lvgl_port_lock(500)) return;
    if (s_screen && lv_screen_active() != s_screen) lv_screen_load(s_screen);
    if (gui_view_exists((rock_gui_view_mode_t)view_index)) {
        gui_switch_view((rock_gui_view_mode_t)view_index);
    }
    lvgl_port_unlock();
}

bool rock_gui_show_home(void)
{
    if (!s_gui_active || !lvgl_port_lock(500)) return false;
    if (s_screen && lv_screen_active() != s_screen) lv_screen_load(s_screen);
    // No-op when Home is already the active view: do not even enter the tab
    // switch path, avoiding any redraw or state change on replay.
    if (gui_active_view() != VIEW_HOME) {
        gui_switch_tab(ROCK_GUI_TAB_HOME);
    }
    lvgl_port_unlock();
    return true;
}

void rock_gui_trigger(const char *action)
{
    if (!action || !lvgl_port_lock(500)) return;
    if (!strcmp(action, "VOICE")) {
        gui_enqueue_event(ROCK_UI_EVT_VOICE_TOGGLE, NULL, 0);
    } else if (!strncmp(action, "TAB:", 4)) {
        if (!strcmp(action + 4, "RADIO")) gui_switch_tab(ROCK_GUI_TAB_RADIO);
        else if (!strcmp(action + 4, "WEATHER")) gui_switch_tab(ROCK_GUI_TAB_WEATHER);
        else if (!strcmp(action + 4, "PC")) gui_switch_tab(ROCK_GUI_TAB_PC);
        else if (!strcmp(action + 4, "HOME")) gui_switch_tab(ROCK_GUI_TAB_HOME);
    } else if (!strcmp(action, "STALE")) {
        rock_gui_mark_catalog_stale();
    } else if (!strncmp(action, "DASH:", 5)) {
        gui_dashboard_debug_apply(action + 5);
    } else if (!strcmp(action, "LOADMORE_ERR")) {
        gui_catalog_load_more_error();
    } else if (!strcmp(action, "CATALOG_EMPTY")) {
        gui_overlay_set(GUI_OVERLAY_EMPTY, "Каталог пуст", "Список станций на сервере пуст", true);
    } else if (gui_now_playing_trigger(action)) {
    } else if (gui_overlay_trigger(action)) {
    } else if (gui_catalog_trigger(action)) {
    } else if (gui_cast_trigger(action)) {
    } else if (!strncmp(action, "STATIONID:", 10)) {
        const char *station_id = action + 10;
        if (*station_id && strlen(station_id) <= 128 &&
            strspn(station_id, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._~") == strlen(station_id)) {
            ESP_LOGI(TAG, "Serial trigger station id='%s'", station_id);
            gui_enqueue_event(ROCK_UI_EVT_PLAY_STATION, station_id, 0);
        }
    }
    else if (!strncmp(action, "STATION:", 8)) {
        int row = atoi(action + 8);
        station_row_ui_t *rows = gui_catalog_rows();
        if (row >= 0 && row < ROCK_GUI_MAX_STATIONS && !gui_catalog_stale() &&
            !lv_obj_has_flag(rows[row].row, LV_OBJ_FLAG_HIDDEN)) {
            ESP_LOGI(TAG, "Serial trigger station row=%d id='%s'", row, rows[row].station_id);
            lv_obj_send_event(rows[row].row, LV_EVENT_CLICKED, NULL);
        } else {
            ESP_LOGW(TAG, "Serial trigger station row=%d invalid (stale=%d hidden=%d)",
                     row, gui_catalog_stale(),
                     (row >= 0 && row < ROCK_GUI_MAX_STATIONS) ? lv_obj_has_flag(rows[row].row, LV_OBJ_FLAG_HIDDEN) : -1);
        }
    }
    lvgl_port_unlock();
}

void rock_gui_log_debug_state(void)
{
    const char *view = "NP";
    switch (s_active_view) {
        case VIEW_CATALOG: view = "CATALOG"; break;
        case VIEW_WEATHER: view = "WEATHER"; break;
        case VIEW_PC: view = "PC"; break;
        case VIEW_HOME: view = "HOME"; break;
        default: break;
    }
    ESP_LOGI(TAG, "ui view=%s rows=%u stale=%d playback=%d volume=%u",
             view,
             (unsigned)gui_catalog_rows_count(), (int)s_catalog_stale,
             (int)s_playback_status, (unsigned)s_volume_level);
}
