// GUI facade after the phase-4 split: owns the shell (header, viewport,
// ticker), the UI state and event queue, the view registry and every public
// rock_gui_* entry point. Views and shared widgets live in the sibling
// gui/rock_gui_widgets*.c and gui/rock_gui_views_*.c files; rock_gui.h (the
// Rust-bound ABI) is unchanged.

#include "rock_gui.h"
#include "rock_gui_internal.h"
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

static bool s_gui_active = false;

// FreeRTOS queue for UI events
static QueueHandle_t s_ui_event_queue = NULL;

// Active state
static rock_gui_view_mode_t s_active_view = VIEW_NOW_PLAYING;
static rock_gui_playback_t s_playback_status = ROCK_GUI_PLAYBACK_IDLE;
static char s_station_id[129] = "";
static uint8_t s_volume_level = 65;
static bool s_volume_muted = false;
static bool s_catalog_stale = false;
static char s_cast_receiver_name[129] = {0};
static bool s_wake_muted = false;
static int s_voice_label_state = 0;
static void wake_mute_label(bool muted);
static const char *voice_label_text(int state);

// Metrics
static uint32_t s_fps = 0;
static uint32_t s_frame_counter = 0;
static int64_t s_last_fps_time_us = 0;

// Shell widgets
static lv_obj_t *s_screen = NULL;
static lv_obj_t *s_header = NULL;
static lv_obj_t *s_lbl_logo = NULL;
static lv_obj_t *s_lbl_section = NULL;
static lv_obj_t *s_lbl_wifi = NULL;
static lv_obj_t *s_lbl_server = NULL;
static lv_obj_t *s_lbl_clock = NULL;
static lv_obj_t *s_lbl_voice = NULL;

static lv_obj_t *s_viewport = NULL;

// Bottom bar: top-level tab buttons + status ticker
static lv_obj_t *s_ticker_bar = NULL;
static lv_obj_t *s_ticker_dot = NULL;
static lv_obj_t *s_lbl_ticker = NULL;
static lv_obj_t *s_tab_btns[ROCK_GUI_TAB_COUNT] = {0};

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

static void gui_tabs_refresh(void);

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

// ---------------------------------------------------------------------------
// Visualizer and Timer Update
// ---------------------------------------------------------------------------

static void spectrum_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    s_frame_counter++;
    int64_t now_us = esp_timer_get_time();
    if (now_us - s_last_fps_time_us >= 1000000) {
        s_fps = s_frame_counter;
        s_frame_counter = 0;
        s_last_fps_time_us = now_us;

        // Update clock every second
        time_t now = time(NULL);
        struct tm tm_buf;
        localtime_r(&now, &tm_buf);
        char clock_str[16];
        snprintf(clock_str, sizeof(clock_str), "%02d:%02d", tm_buf.tm_hour, tm_buf.tm_min);
        if (s_lbl_clock) {
            lv_label_set_text(s_lbl_clock, clock_str);
        }

#if CONFIG_ROCK_UI_DEBUG_OVERLAY
        if (s_lbl_ticker) {
            uint32_t fft_us = rock_spectrum_get_cpu_us();
            size_t free_heap = esp_get_free_heap_size();
            lv_label_set_text_fmt(s_lbl_ticker, "FPS: %lu | Heap: %u KB | FFT: %lu us",
                                  (unsigned long)s_fps, (unsigned)(free_heap / 1024), (unsigned long)fft_us);
        }
#endif
    }

    // Read real FFT spectrum bands
    static float bands[SPECTRUM_BANDS_COUNT];
    rock_spectrum_get_bands(bands);
    gui_now_playing_spectrum_update(bands,
        s_playback_status == ROCK_GUI_PLAYBACK_PLAYING);
}

// ---------------------------------------------------------------------------
// Construction of the shell
// ---------------------------------------------------------------------------

static void make_header(lv_obj_t *parent)
{
    s_header = lv_obj_create(parent);
    lv_obj_remove_style_all(s_header);
    lv_obj_set_size(s_header, 800, ROCK_HEADER_HEIGHT);
    lv_obj_set_pos(s_header, 0, 0);
    lv_obj_set_style_bg_color(s_header, ROCK_COLOR_PANEL, 0);
    lv_obj_set_style_bg_opa(s_header, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_left(s_header, 16, 0);
    lv_obj_set_style_pad_right(s_header, 16, 0);
    lv_obj_set_flex_flow(s_header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_lbl_logo = lv_label_create(s_header);
    lv_label_set_text(s_lbl_logo, "ROCKCAST");
    lv_obj_set_style_text_color(s_lbl_logo, ROCK_COLOR_ACCENT, 0);
    lv_obj_set_style_text_font(s_lbl_logo, &font_inter_18, 0);

    s_lbl_section = lv_label_create(s_header);
    lv_label_set_text(s_lbl_section, "• Сейчас играет");
    lv_obj_set_style_text_color(s_lbl_section, ROCK_COLOR_MUTED, 0);
    lv_obj_set_style_text_font(s_lbl_section, &font_inter_14, 0);
    lv_obj_set_style_pad_left(s_lbl_section, 8, 0);
    lv_obj_set_flex_grow(s_lbl_section, 1);

    s_lbl_voice = lv_label_create(s_header);
    lv_label_set_text(s_lbl_voice, "");
    lv_obj_set_style_text_font(s_lbl_voice, &font_inter_14, 0);
    lv_obj_set_style_text_color(s_lbl_voice, ROCK_COLOR_MIC_AMBER, 0);
    lv_obj_set_style_pad_right(s_lbl_voice, 12, 0);

    s_lbl_wifi = lv_label_create(s_header);
    lv_label_set_text(s_lbl_wifi, ROCK_ICON_WIFI " Wi-Fi");
    lv_obj_set_style_text_color(s_lbl_wifi, ROCK_COLOR_MUTED, 0);
    lv_obj_set_style_text_font(s_lbl_wifi, &font_inter_14, 0);
    lv_obj_set_style_pad_right(s_lbl_wifi, 16, 0);

    s_lbl_server = lv_label_create(s_header);
    lv_label_set_text(s_lbl_server, "Server: OK");
    lv_obj_set_style_text_color(s_lbl_server, ROCK_COLOR_FG, 0);
    lv_obj_set_style_text_font(s_lbl_server, &font_inter_14, 0);
    lv_obj_set_style_pad_right(s_lbl_server, 16, 0);

    s_lbl_clock = lv_label_create(s_header);
    lv_label_set_text(s_lbl_clock, "12:00");
    lv_obj_set_style_text_color(s_lbl_clock, ROCK_COLOR_FG, 0);
    lv_obj_set_style_text_font(s_lbl_clock, &font_hack_16, 0);
}

static void on_tab_click(lv_event_t *e)
{
    rock_gui_tab_t tab = (rock_gui_tab_t)(intptr_t)lv_event_get_user_data(e);
    if (tab < ROCK_GUI_TAB_COUNT) gui_switch_tab(tab);
}

static void gui_tabs_refresh(void)
{
    const rock_gui_view_reg_t *reg = find_view_reg(s_active_view);
    rock_gui_tab_t active = reg ? reg->tab : ROCK_GUI_TAB_RADIO;

    for (int i = 0; i < ROCK_GUI_TAB_COUNT; i++) {
        lv_obj_t *btn = s_tab_btns[i];
        if (!btn) continue;
        bool is_active = (i == (int)active);
        lv_obj_set_style_bg_color(btn, is_active ? ROCK_COLOR_ACCENT : ROCK_COLOR_PANEL_2, 0);
        lv_obj_set_style_border_color(btn, is_active ? ROCK_COLOR_ACCENT : ROCK_COLOR_BORDER, 0);
        lv_obj_set_style_border_width(btn, 1, 0);
        lv_obj_t *lbl = lv_obj_get_child(btn, 0);
        if (lbl) lv_obj_set_style_text_color(lbl, is_active ? ROCK_COLOR_WHITE : ROCK_COLOR_MUTED, 0);
    }
}

static void make_ticker(lv_obj_t *parent)
{
    s_ticker_bar = lv_obj_create(parent);
    lv_obj_remove_style_all(s_ticker_bar);
    lv_obj_remove_flag(s_ticker_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(s_ticker_bar, 800, ROCK_TAB_BAR_HEIGHT);
    lv_obj_set_pos(s_ticker_bar, 0, ROCK_TAB_BAR_Y);
    lv_obj_set_style_bg_color(s_ticker_bar, ROCK_COLOR_PANEL, 0);
    lv_obj_set_style_bg_opa(s_ticker_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_left(s_ticker_bar, 12, 0);
    lv_obj_set_style_pad_right(s_ticker_bar, 16, 0);
    lv_obj_set_style_pad_column(s_ticker_bar, 8, 0);
    lv_obj_set_flex_flow(s_ticker_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_ticker_bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    // Four touch-sized top-level tabs, always visible across views and overlays.
    static const struct {
        const char *label;
        int32_t width;
    } tabs[ROCK_GUI_TAB_COUNT] = {
        [ROCK_GUI_TAB_RADIO] = { "Радио", 92 },
        [ROCK_GUI_TAB_WEATHER] = { "Погода", 104 },
        [ROCK_GUI_TAB_PC] = { "ПК", 72 },
        [ROCK_GUI_TAB_HOME] = { "Дом", 84 },
    };
    for (int i = 0; i < ROCK_GUI_TAB_COUNT; i++) {
        s_tab_btns[i] = gui_make_button(s_ticker_bar, tabs[i].width, 48, tabs[i].label,
                                         &font_inter_14, on_tab_click, (void *)(intptr_t)i);
        lv_obj_set_style_radius(s_tab_btns[i], ROCK_RADIUS_BUTTON, 0);
        lv_obj_set_style_border_width(s_tab_btns[i], 1, 0);
        lv_obj_set_style_bg_color(s_tab_btns[i], ROCK_COLOR_PANEL_2, 0);
        lv_obj_set_style_border_color(s_tab_btns[i], ROCK_COLOR_BORDER, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(s_tab_btns[i], 0), ROCK_COLOR_MUTED, 0);
    }

    // Ticker box fills the remaining width to the right of the tabs.
    lv_obj_t *ticker_box = lv_obj_create(s_ticker_bar);
    lv_obj_remove_style_all(ticker_box);
    lv_obj_remove_flag(ticker_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(ticker_box, 388, 48);
    lv_obj_remove_flag(ticker_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(ticker_box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ticker_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(ticker_box, 10, 0);

    // Status dot (phase 3): green playing / amber buffering / red error / muted idle
    s_ticker_dot = lv_obj_create(ticker_box);
    lv_obj_remove_style_all(s_ticker_dot);
    lv_obj_set_size(s_ticker_dot, 9, 9);
    lv_obj_set_style_radius(s_ticker_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_ticker_dot, ROCK_COLOR_MUTED, 0);
    lv_obj_set_style_bg_opa(s_ticker_dot, LV_OPA_COVER, 0);

    s_lbl_ticker = lv_label_create(ticker_box);
    lv_label_set_text(s_lbl_ticker, "Готов к воспроизведению. Выберите станцию из каталога.");
    lv_label_set_long_mode(s_lbl_ticker, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_width(s_lbl_ticker, 369);
    lv_obj_set_style_text_color(s_lbl_ticker, ROCK_COLOR_MUTED, 0);
    lv_obj_set_style_text_font(s_lbl_ticker, &font_inter_14, 0);
}

// ---------------------------------------------------------------------------
// Public C API Implementation
// ---------------------------------------------------------------------------

int rock_gui_start(void)
{
    if (s_gui_active) {
        if (!lvgl_port_lock(1000)) return -1;
        lv_screen_load(s_screen);
        lvgl_port_unlock();
        return 0;
    }
    ESP_LOGI(TAG, "Starting RockCast native station GUI...");

    if (!s_ui_event_queue) {
        s_ui_event_queue = xQueueCreate(32, sizeof(rock_ui_event_t));
        if (!s_ui_event_queue) {
            ESP_LOGE(TAG, "Failed to create UI event queue");
            return -1;
        }
    }

    // Initialize real FFT spectrum analyzer on Core 0
    if (rock_spectrum_init() != 0) {
        ESP_LOGE(TAG, "Audio spectrum init failed");
    }

    if (!lvgl_port_lock(2000)) {
        ESP_LOGE(TAG, "Failed to acquire LVGL port lock");
        return -1;
    }

    rock_ui_splash_dismiss();
    s_screen = lv_obj_create(NULL);
    lv_obj_remove_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_screen_load(s_screen);
    lv_obj_set_style_bg_color(s_screen, ROCK_COLOR_BG, 0);
    lv_obj_set_style_bg_opa(s_screen, LV_OPA_COVER, 0);

    make_header(s_screen);
    make_ticker(s_screen);

    s_viewport = lv_obj_create(s_screen);
    lv_obj_remove_style_all(s_viewport);
    lv_obj_set_size(s_viewport, 800, ROCK_CONTENT_HEIGHT);
    lv_obj_set_pos(s_viewport, 0, ROCK_HEADER_HEIGHT);

    // Shared player bar sits above the viewport (and overlays) so playback
    // controls and station state remain reachable on every tab that shows it.
    gui_player_bar_build(s_screen);

    for (size_t i = 0; i < sizeof(s_view_registry) / sizeof(s_view_registry[0]); i++) {
        s_view_registry[i].build(s_viewport);
    }
    gui_overlay_build(s_viewport);
    gui_cast_build(s_viewport);

    // Register 30 FPS update timer for FFT visualizer and ticker clock
    lv_timer_create(spectrum_timer_cb, 34, NULL);

    // No built-in catalog: rows stay hidden until the server page arrives
    // (ROCK_UI_EVT_CATALOG_BROWSE -> rock_gui_set_browse_stations).
    gui_catalog_hide_rows();

    s_gui_active = true;

    gui_switch_view(VIEW_NOW_PLAYING);
    gui_icons_start();

    // Serial diagnostics console (rock_serial.c); started here because its
    // CMD:UI:* actions target widgets that exist only from this point on.
    rock_serial_start();

    lvgl_port_unlock();
    ESP_LOGI(TAG, "RE8WAKE auto-detection disabled; voice search remains manual");
    ESP_LOGI(TAG, "RockCast native station GUI started successfully");
    return 0;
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

void rock_gui_catalog_begin(const rock_gui_station_item_t *items, size_t count,
                            const char *next_cursor)
{
    if (!lvgl_port_lock(1000)) return;
    s_catalog_stale = false;
    gui_catalog_begin(items, count, next_cursor);
    lvgl_port_unlock();
}

void rock_gui_catalog_append(const rock_gui_station_item_t *items, size_t count,
                             const char *next_cursor)
{
    if (!lvgl_port_lock(1000)) return;
    s_catalog_stale = false;
    gui_catalog_append(items, count, next_cursor);
    lvgl_port_unlock();
}

void rock_gui_set_browse_stations(const rock_gui_station_item_t *items, size_t count,
                                  const char *next_cursor)
{
    rock_gui_catalog_begin(items, count, next_cursor);
}

void rock_gui_set_search_results(const rock_gui_station_item_t *items, size_t count)
{
    if (!lvgl_port_lock(1000)) return;
    s_catalog_stale = false;
    gui_catalog_set_search_results(items, count);
    lvgl_port_unlock();
}

void rock_gui_set_favourite_page(const rock_gui_station_item_t *items, size_t count,
                                 size_t total, size_t page)
{
    if (!lvgl_port_lock(1000)) return;
    gui_catalog_set_favourite_page(items, count, total, page);
    lvgl_port_unlock();
}

void rock_gui_set_favourite_ids(const char *const *ids, size_t count, bool writable)
{
    if (!lvgl_port_lock(1000)) return;
    gui_favourite_ids_set(ids, count, writable);
    gui_catalog_set_favourite_total(count);
    station_row_ui_t *rows = gui_catalog_rows();
    for (size_t i = 0; i < gui_catalog_rows_count(); i++) {
        lv_label_set_text(rows[i].star_lbl,
            gui_favourite_contains(rows[i].station_id) ? "*" : "+");
        lv_obj_set_style_text_color(rows[i].star_lbl,
            gui_favourite_contains(rows[i].station_id) ? ROCK_COLOR_GOLD_STAR : ROCK_COLOR_MUTED, 0);
    }
    lvgl_port_unlock();
}

bool rock_gui_favourites_visible(void)
{
    if (!lvgl_port_lock(500)) return false;
    bool visible = gui_active_view() == VIEW_CATALOG && gui_catalog_favourites_active();
    lvgl_port_unlock();
    return visible;
}

static bool radio_tab_active_locked(void)
{
    const rock_gui_view_reg_t *reg = find_view_reg(s_active_view);
    return reg && reg->tab == ROCK_GUI_TAB_RADIO;
}

void rock_gui_show_radio_overlay(rock_gui_radio_overlay_kind_t kind, const char *message)
{
    if (!lvgl_port_lock(500)) return;
    if (radio_tab_active_locked()) {
        switch (kind) {
            case ROCK_GUI_RADIO_OVERLAY_LOADING:
                gui_overlay_set(GUI_OVERLAY_LOADING, message, NULL, false);
                break;
            case ROCK_GUI_RADIO_OVERLAY_EMPTY: {
                const char *desc = NULL;
                if (message && !strcmp(message, "Каталог пуст")) {
                    desc = "Список станций на сервере пуст";
                }
                gui_overlay_set(GUI_OVERLAY_EMPTY, message, desc, true);
                break;
            }
            case ROCK_GUI_RADIO_OVERLAY_OFFLINE:
                gui_overlay_set(GUI_OVERLAY_OFFLINE, message, NULL, true);
                break;
            case ROCK_GUI_RADIO_OVERLAY_ERROR:
                gui_catalog_reset_fetching();
                gui_overlay_set(GUI_OVERLAY_ERROR, NULL, message, true);
                break;
            default:
                break;
        }
    }
    lvgl_port_unlock();
}

void rock_gui_catalog_load_more_error(void)
{
    if (!lvgl_port_lock(1000)) return;
    gui_catalog_load_more_error();
    lvgl_port_unlock();
}

void rock_gui_catalog_search_busy(bool busy)
{
    if (!lvgl_port_lock(500)) return;
    gui_catalog_search_busy(busy);
    lvgl_port_unlock();
}

void rock_gui_voice_state(int state)
{
    if (!lvgl_port_lock(500)) return;
    if (state < 0) state = 0;
    s_voice_label_state = state;
    if (s_lbl_voice) {
        lv_label_set_text(s_lbl_voice, voice_label_text(state));
    }
    gui_catalog_voice_state(state);
    np_transport_voice_state(state);
    lvgl_port_unlock();
}

// RE-8 user mute is persistent (NVS) and survives reboots; the header label
// keeps it visible while idle so a muted device does not look broken.  This
// facade owns when the setting is written (control_platform only stores
// bytes).  NVS writes must not run from PSRAM-stack tasks (the flash cache is
// disabled during the write), so the persistent part is applied by a small
// internal-stack worker fed from a single-slot queue: latest request wins.
// Voice session header label; a muted microphone wins over any session text
// because "not listening" is the dominating user-facing fact.
static const char *voice_label_text(int state)
{
    static const char *const labels[] = {
        "", "Подключаю голос...", "Слушаю • Отмена", "Обрабатываю • Отмена",
        "Ищу станции", "Речь не распознана", "Уточните команду",
        "Команда не поддерживается", "Голос: таймаут", "Нет связи для голоса",
        "Ошибка распознавания", "Команда не выполнена", "Голос отменён",
        "Недостаточно памяти для голоса",
        "Не удалось разобрать команду",
    };
    if (state < 0 || state >= (int)(sizeof(labels) / sizeof(labels[0]))) state = 0;
    return s_wake_muted ? "Микрофон выкл" : labels[state];
}

static void wake_mute_label(bool muted)
{
    if (!lvgl_port_lock(500)) return;
    s_wake_muted = muted;
    if (s_lbl_voice) {
        lv_label_set_text(s_lbl_voice, voice_label_text(s_voice_label_state));
    }
    lvgl_port_unlock();
}

static void wake_mute_worker(void *arg)
{
    QueueHandle_t queue = arg;
    bool muted = false;
    while (xQueueReceive(queue, &muted, portMAX_DELAY) == pdTRUE) {
        if (rock_settings_wake_mute_save(muted ? 1u : 0u) != 0) {
            ESP_LOGW(TAG, "RE8WAKE mute persist failed (runtime flag still applied)");
        } else {
            ESP_LOGI(TAG, "RE8WAKE muted=%d persisted", (int)muted);
        }
    }
    vTaskDelete(NULL);
}

void rock_gui_set_wake_muted(bool muted)
{
    static QueueHandle_t queue;
    rock_wake_set_muted(muted);
    rock_voice_set_muted(muted);
    wake_mute_label(muted);
    if (!queue) {
        queue = xQueueCreate(1, sizeof(bool));
        if (!queue ||
            xTaskCreate(wake_mute_worker, "wake_mute", 6144, queue, 4, NULL) != pdPASS) {
            if (queue) vQueueDelete(queue);
            queue = NULL;
            ESP_LOGW(TAG, "RE8WAKE mute worker unavailable (runtime flag only)");
            return;
        }
    }
    xQueueOverwrite(queue, &muted);
}

void rock_gui_catalog_set_busy(bool busy)
{
    rock_gui_catalog_search_busy(busy);
}

void rock_gui_show_loading(const char *message)
{
    if (!lvgl_port_lock(500)) return;
    gui_overlay_set(GUI_OVERLAY_LOADING, message, NULL, false);
    lvgl_port_unlock();
}

void rock_gui_show_empty(const char *message)
{
    if (!lvgl_port_lock(500)) return;
    const char *desc = NULL;
    if (message && !strcmp(message, "Каталог пуст")) {
        desc = "Список станций на сервере пуст";
    }
    gui_overlay_set(GUI_OVERLAY_EMPTY, message, desc, true);
    lvgl_port_unlock();
}

void rock_gui_show_offline(const char *message)
{
    if (!lvgl_port_lock(500)) return;
    gui_overlay_set(GUI_OVERLAY_OFFLINE, message, NULL, true);
    lvgl_port_unlock();
}

void rock_gui_show_error(const char *message)
{
    if (!lvgl_port_lock(500)) return;
    gui_catalog_reset_fetching();
    gui_overlay_set(GUI_OVERLAY_ERROR, NULL, message, true);
    lvgl_port_unlock();
}

void rock_gui_dismiss_state(void)
{
    if (!lvgl_port_lock(500)) return;
    gui_overlay_hide();
    lvgl_port_unlock();
}

void rock_gui_show_cast_menu(bool scanning)
{
    if (!lvgl_port_lock(500)) return;
    gui_cast_menu_show(scanning);
    lvgl_port_unlock();
}

void rock_gui_set_cast_devices(const rock_gui_cast_item_t *items, size_t count)
{
    if (!lvgl_port_lock(500)) return;
    gui_cast_set_devices(items, count);
    lvgl_port_unlock();
}

void rock_gui_dismiss_cast_menu(void)
{
    if (!lvgl_port_lock(500)) return;
    gui_cast_menu_dismiss();
    lvgl_port_unlock();
}

void rock_gui_update_cast_status(bool is_casting, const char *receiver_name)
{
    rock_player_set_cast_active(is_casting);

    if (!lvgl_port_lock(500)) return;

    if (receiver_name && receiver_name[0]) {
        strncpy(s_cast_receiver_name, receiver_name, sizeof(s_cast_receiver_name) - 1);
    } else {
        s_cast_receiver_name[0] = '\0';
    }

    gui_now_playing_apply_cast_state(is_casting, s_cast_receiver_name);
    gui_cast_apply_active_output(is_casting);

    lvgl_port_unlock();
}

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
    if (find_view_reg((rock_gui_view_mode_t)view_index)) {
        gui_switch_view((rock_gui_view_mode_t)view_index);
    }
    lvgl_port_unlock();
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
