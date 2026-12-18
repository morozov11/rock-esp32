// GUI facade after the phase-4 split: owns the shell (header, viewport,
// ticker), the UI state and event queue, the view registry and every public
// rock_gui_* entry point. Views and shared widgets live in the sibling
// gui/rock_gui_widgets*.c and gui/rock_gui_views_*.c files; rock_gui.h (the
// Rust-bound ABI) is unchanged.

#include "rock_gui.h"
#include "rock_gui_internal.h"
#include "rock_gui_state_internal.h"
#include "rock_ui_tokens.h"
#include "rock_fonts.h"
#include "audio_spectrum.h"
#include "rock_player.h"
#include "rock_ui_screens.h"
#include "rock_serial.h"
#include "control_platform.h"
#include "rock_wake_probe.h"

#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <limits.h>

static const char *TAG = "rock-gui";

bool s_gui_active = false;

// FreeRTOS queue for UI events
QueueHandle_t s_ui_event_queue = NULL;

// Active state
rock_gui_view_mode_t s_active_view = VIEW_NOW_PLAYING;
rock_gui_playback_t s_playback_status = ROCK_GUI_PLAYBACK_IDLE;
char s_station_id[129] = "";
uint8_t s_volume_level = 65;
bool s_volume_muted = false;
bool s_catalog_stale = false;
char s_cast_receiver_name[129] = {0};
bool s_wake_muted = false;
int s_voice_label_state = 0;

// Metrics
uint32_t s_fps = 0;
uint32_t s_frame_counter = 0;
int64_t s_last_fps_time_us = 0;

// Shell widgets
lv_obj_t *s_screen = NULL;
lv_obj_t *s_header = NULL;
lv_obj_t *s_lbl_logo = NULL;
lv_obj_t *s_lbl_section = NULL;
lv_obj_t *s_lbl_wifi = NULL;
lv_obj_t *s_lbl_server = NULL;
lv_obj_t *s_lbl_clock = NULL;
lv_obj_t *s_lbl_voice = NULL;

lv_obj_t *s_viewport = NULL;

// Bottom bar: top-level tab buttons + status ticker
lv_obj_t *s_ticker_bar = NULL;
lv_obj_t *s_ticker_dot = NULL;
lv_obj_t *s_lbl_ticker = NULL;
lv_obj_t *s_tab_btns[ROCK_GUI_TAB_COUNT] = {0};

// View registry (phase 4): adding a screen = one view file + one row here;
// switch_view walks this table instead of an enum+switch. The tab field maps
// each leaf view to its top-level tab; Radio owns both Now Playing and Catalog.
typedef struct {
    rock_gui_view_mode_t mode;
    rock_gui_tab_t tab;
    void (*build)(lv_obj_t *parent);
    void (*show)(void);
    void (*hide)(void);
    const char *section_label;
    bool shows_player;
} rock_gui_view_reg_t;

static const rock_gui_view_reg_t s_view_registry[] = {
    { VIEW_NOW_PLAYING, ROCK_GUI_TAB_RADIO, gui_now_playing_build, gui_now_playing_show, gui_now_playing_hide, "• Сейчас играет", true },
    { VIEW_CATALOG, ROCK_GUI_TAB_RADIO, gui_catalog_build, gui_catalog_show, gui_catalog_hide, "• Каталог станций", false },
    { VIEW_WEATHER, ROCK_GUI_TAB_WEATHER, gui_weather_build, gui_weather_show, gui_weather_hide, "• Погода", true },
    { VIEW_PC, ROCK_GUI_TAB_PC, gui_pc_build, gui_pc_show, gui_pc_hide, "• ПК", true },
    { VIEW_HOME, ROCK_GUI_TAB_HOME, gui_home_build, gui_home_show, gui_home_hide, "• Дом", true },
};


// ------------------------------------------------- state & shell accessors ---

void gui_enqueue_event(rock_ui_event_type_t type, const char *text, int16_t val)
{
    if (!s_ui_event_queue) return;
    if (type == ROCK_UI_EVT_VOICE_TOGGLE) {
        int action = rock_voice_toggle_capture();
        if (action != 0) {
            rock_voice_clear_preroll();
            rock_gui_voice_state(action > 0 ? 12 : rock_voice_state());
            return;
        }
        rock_gui_voice_state(2);
    }
    rock_ui_event_t evt;
    memset(&evt, 0, sizeof(evt));
    evt.type = type;
    evt.value = val;
    if (text) {
        strncpy(evt.text, text, sizeof(evt.text) - 1);
    }
    if (xQueueSend(s_ui_event_queue, &evt, 0) != pdTRUE) {
        // Zero-timeout send on a full queue drops the event; at least leave
        // a trace of which interaction was lost.
        ESP_LOGW(TAG, "UI event queue full, dropped event type=%d", (int)type);
        if (type == ROCK_UI_EVT_VOICE_TOGGLE) {
            rock_voice_cancel();
            rock_voice_clear_preroll();
            rock_gui_voice_state(12);
        }
    }
}

static const rock_gui_view_reg_t *find_view_reg(rock_gui_view_mode_t view)
{
    for (size_t i = 0; i < sizeof(s_view_registry) / sizeof(s_view_registry[0]); i++) {
        if (s_view_registry[i].mode == view) return &s_view_registry[i];
    }
    return NULL;
}

void gui_switch_view(rock_gui_view_mode_t view)
{
    const rock_gui_view_reg_t *reg = find_view_reg(view);
    if (!reg) return;

    s_active_view = view;
    gui_overlay_hide();
    gui_cast_hide();
    for (size_t i = 0; i < sizeof(s_view_registry) / sizeof(s_view_registry[0]); i++) {
        s_view_registry[i].hide();
    }

    reg->show();
    if (s_lbl_section) lv_label_set_text(s_lbl_section, reg->section_label);
    gui_player_bar_set_visible(reg->shows_player);
    gui_tabs_refresh();
    gui_icons_refresh();
}

void gui_switch_tab(rock_gui_tab_t tab)
{
    switch (tab) {
        case ROCK_GUI_TAB_RADIO:
            // Radio's root is Now Playing; Catalog stays intact behind it so
            // the Каталог button restores the preserved search/list state.
            if (s_active_view != VIEW_NOW_PLAYING) gui_switch_view(VIEW_NOW_PLAYING);
            break;
        case ROCK_GUI_TAB_WEATHER:
            if (s_active_view != VIEW_WEATHER) gui_switch_view(VIEW_WEATHER);
            break;
        case ROCK_GUI_TAB_PC:
            if (s_active_view != VIEW_PC) gui_switch_view(VIEW_PC);
            break;
        case ROCK_GUI_TAB_HOME:
            if (s_active_view != VIEW_HOME) gui_switch_view(VIEW_HOME);
            break;
        default:
            break;
    }
}

rock_gui_view_mode_t gui_active_view(void)
{
    return s_active_view;
}

bool gui_catalog_stale(void)
{
    return s_catalog_stale;
}

rock_gui_playback_t gui_playback_status(void)
{
    return s_playback_status;
}

void gui_set_station_id(const char *station_id)
{
    snprintf(s_station_id, sizeof(s_station_id), "%s", station_id);
}

const char *gui_station_id(void)
{
    return s_station_id;
}

lv_obj_t *gui_screen(void)
{
    return s_screen;
}

lv_obj_t *gui_ticker_label(void)
{
    return s_lbl_ticker;
}

bool gui_view_exists(rock_gui_view_mode_t view)
{
    return find_view_reg(view) != NULL;
}

rock_gui_tab_t gui_active_tab(void)
{
    const rock_gui_view_reg_t *reg = find_view_reg(s_active_view);
    return reg ? reg->tab : ROCK_GUI_TAB_RADIO;
}

bool gui_radio_tab_active_locked(void)
{
    const rock_gui_view_reg_t *reg = find_view_reg(s_active_view);
    return reg && reg->tab == ROCK_GUI_TAB_RADIO;
}

void gui_build_views(lv_obj_t *viewport)
{
    for (size_t i = 0; i < sizeof(s_view_registry) / sizeof(s_view_registry[0]); i++) {
        s_view_registry[i].build(viewport);
    }
}

bool rock_gui_poll_event(rock_ui_event_t *out_event, uint32_t timeout_ms)
{
    if (!s_ui_event_queue || !out_event) return false;
    return xQueueReceive(s_ui_event_queue, out_event, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void rock_gui_flush_events(void)
{
    if (!s_ui_event_queue) return;
    xQueueReset(s_ui_event_queue);
}

void rock_gui_update_playback(rock_gui_playback_t status, const char *station_id,
                              const char *station_name,
                              const char *title, const char *subtitle,
                              uint8_t volume, bool muted)
{
    if (!lvgl_port_lock(0)) return;

    s_playback_status = status;
    s_volume_level = volume;
    s_volume_muted = muted;

    gui_now_playing_update_meta(station_id, station_name, title, subtitle);
    gui_now_playing_update_transport(status, volume, muted);

    if (s_ticker_dot) {
        switch (status) {
            case ROCK_GUI_PLAYBACK_PLAYING:
                lv_obj_set_style_bg_color(s_ticker_dot, ROCK_COLOR_GREEN, 0);
                break;
            case ROCK_GUI_PLAYBACK_BUFFERING:
                lv_obj_set_style_bg_color(s_ticker_dot, ROCK_COLOR_WARN, 0);
                break;
            case ROCK_GUI_PLAYBACK_ERROR:
                lv_obj_set_style_bg_color(s_ticker_dot, ROCK_COLOR_ERROR, 0);
                break;
            default:
                lv_obj_set_style_bg_color(s_ticker_dot, ROCK_COLOR_MUTED, 0);
                break;
        }
    }

    if (s_lbl_ticker) {
        switch (status) {
            case ROCK_GUI_PLAYBACK_PLAYING:
                lv_label_set_text_fmt(s_lbl_ticker, "Воспроизведение: %s", gui_now_playing_station_text());
                break;
            case ROCK_GUI_PLAYBACK_BUFFERING:
                lv_label_set_text(s_lbl_ticker, "Буферизация потока станции...");
                break;
            case ROCK_GUI_PLAYBACK_PAUSED:
                lv_label_set_text(s_lbl_ticker, "Пауза");
                break;
            case ROCK_GUI_PLAYBACK_STOPPED:
                lv_label_set_text(s_lbl_ticker, "Воспроизведение остановлено");
                break;
            case ROCK_GUI_PLAYBACK_ERROR:
                lv_label_set_text(s_lbl_ticker, "Ошибка воспроизведения аудио");
                break;
            default:
                break;
        }
    }

    lvgl_port_unlock();
}

void rock_gui_update_connectivity(int rssi, bool wifi_connected, bool server_connected)
{
    static int last_rssi = INT_MIN;
    static bool last_wifi;
    static bool last_server;
    if (rssi == last_rssi && wifi_connected == last_wifi && server_connected == last_server) return;
    if (!lvgl_port_lock(500)) return;

    last_rssi = rssi;
    last_wifi = wifi_connected;
    last_server = server_connected;

    if (s_lbl_wifi) {
        if (wifi_connected) {
            lv_label_set_text_fmt(s_lbl_wifi, ROCK_ICON_WIFI " %d dBm", rssi);
            lv_obj_set_style_text_color(s_lbl_wifi, ROCK_COLOR_FG, 0);
        } else {
            lv_label_set_text(s_lbl_wifi, ROCK_ICON_WIFI " Нет связи");
            lv_obj_set_style_text_color(s_lbl_wifi, ROCK_COLOR_WARN, 0);
        }
    }

    if (s_lbl_server) {
        if (server_connected) {
            lv_label_set_text(s_lbl_server, "RockServer: OK");
            lv_obj_set_style_text_color(s_lbl_server, ROCK_COLOR_FG, 0);
        } else {
            lv_label_set_text(s_lbl_server, "RockServer: OFF");
            lv_obj_set_style_text_color(s_lbl_server, ROCK_COLOR_ERROR, 0);
        }
    }

    lvgl_port_unlock();
}
