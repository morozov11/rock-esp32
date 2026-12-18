#pragma once

// Private state and helpers shared by the catalog view modules:
// rock_gui_views_catalog.c (widgets/events/build),
// rock_gui_catalog_state.c (pages, rows, pill, loading),
// rock_gui_catalog_search.c (search/favourites) and
// rock_gui_catalog_trigger.c (serial triggers + scroll pagination).
// Not a public header: contracts stay in rock_gui_internal.h / rock_gui.h.

#include "rock_gui_internal.h"

#include <stdbool.h>
#include <stddef.h>

// Widgets owned by rock_gui_views_catalog.c.
extern lv_obj_t *s_view_catalog;
extern lv_obj_t *s_btn_back;
extern lv_obj_t *s_ta_query;
extern lv_obj_t *s_lbl_count;
extern lv_obj_t *s_kb_catalog;
extern lv_obj_t *s_list_catalog;
extern lv_obj_t *s_pill_box;
extern lv_obj_t *s_lbl_pill;
extern lv_obj_t *s_loupe;
extern lv_obj_t *s_search_spinner;
extern lv_obj_t *s_mic;
extern station_row_ui_t *s_catalog_rows;
extern size_t s_catalog_rows_count;
extern lv_obj_t *s_favourite_chip;

// Data/state owned by rock_gui_catalog_state.c.
extern rock_gui_station_item_t *s_catalog;
extern size_t s_catalog_count;
extern char s_catalog_cursor[513];
extern size_t s_window_start;
extern bool s_fetching_more;
extern bool s_load_more_error;
extern lv_timer_t *s_fetch_timer;
extern bool s_in_scroll_adjust;
extern rock_gui_station_item_t *s_search_items;
extern size_t s_search_count;
extern bool s_search_active;
extern int32_t s_catalog_saved_scroll_y;
extern bool s_favourites_active;
extern rock_gui_station_item_t *s_favourite_items;
extern size_t s_favourite_count;
extern size_t s_favourite_total;
extern size_t s_favourite_page;
extern bool s_favourite_fetching;
extern int32_t s_favourite_saved_scroll_y;

bool radio_tab_active(void);
bool ensure_catalog_rows(void);
bool ensure_search_items(void);
bool ensure_favourite_items(void);
void update_count_label(size_t count);
void update_pill(void);
void on_fetch_timeout(lv_timer_t *timer);
void update_window_rows(void);
void show_previous_rows(void);
void gui_catalog_fold_keyboard(void);
void on_favourite_chip_click(lv_event_t *e);
void on_catalog_list_scrolled(lv_event_t *e);
