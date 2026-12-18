#pragma once

// Shared GUI facade state after splitting rock_gui.c into focused modules:
// rock_gui.c owns the state/view registry, rock_gui_shell.c builds the shell,
// and rock_gui_{catalog,overlay,voice,cast}_api.c plus rock_gui_actions.c
// host the public API groups. Locking contract: callers hold the LVGL port
// lock for every widget/state access unless noted otherwise.

#include "rock_gui_internal.h"

#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include <stdbool.h>
#include <stdint.h>

// Active state (rock_gui.c)
extern bool s_gui_active;
extern QueueHandle_t s_ui_event_queue;
extern rock_gui_view_mode_t s_active_view;
extern rock_gui_playback_t s_playback_status;
extern char s_station_id[129];
extern uint8_t s_volume_level;
extern bool s_volume_muted;
extern bool s_catalog_stale;
extern char s_cast_receiver_name[129];
extern bool s_wake_muted;
extern int s_voice_label_state;

// Metrics (rock_gui.c)
extern uint32_t s_fps;
extern uint32_t s_frame_counter;
extern int64_t s_last_fps_time_us;

// Shell widgets (rock_gui_shell.c)
extern lv_obj_t *s_screen;
extern lv_obj_t *s_header;
extern lv_obj_t *s_lbl_logo;
extern lv_obj_t *s_lbl_section;
extern lv_obj_t *s_lbl_wifi;
extern lv_obj_t *s_lbl_server;
extern lv_obj_t *s_lbl_clock;
extern lv_obj_t *s_lbl_voice;
extern lv_obj_t *s_viewport;
extern lv_obj_t *s_ticker_bar;
extern lv_obj_t *s_ticker_dot;
extern lv_obj_t *s_lbl_ticker;
extern lv_obj_t *s_tab_btns[ROCK_GUI_TAB_COUNT];

// Helpers provided by rock_gui.c (lookup helpers require no caller lock only
// where noted; existing raw contracts stay as documented in rock_gui_internal.h).
bool gui_view_exists(rock_gui_view_mode_t view);
rock_gui_tab_t gui_active_tab(void);
bool gui_radio_tab_active_locked(void);
void gui_build_views(lv_obj_t *viewport);
void gui_tabs_refresh(void);
