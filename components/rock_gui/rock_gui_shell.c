// GUI shell construction: header, top-level tabs/ticker bar, spectrum timer
// and the public rock_gui_start() bootstrap. Split out of rock_gui.c.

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
#include "esp_heap_caps.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char *TAG = "rock-gui";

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

void gui_tabs_refresh(void)
{
    rock_gui_tab_t active = gui_active_tab();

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

    gui_build_views(s_viewport);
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
