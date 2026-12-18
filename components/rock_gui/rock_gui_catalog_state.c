// Catalog data/state: accumulated pages, sliding 20-row window, row fill,
// footer pill/fetch timeout, reset/begin/append and catalog accessors.
// Widget construction and event callbacks live in rock_gui_views_catalog.c.

#include "rock_gui_internal.h"
#include "rock_gui_catalog_internal.h"
#include "rock_ui_tokens.h"
#include "rock_fonts.h"

#include <string.h>
#include <esp_heap_caps.h>
#include <esp_log.h>

static const char *TAG = "rock_gui_cat";

// Catalog responses normally reveal the catalog (existing browse flow), but
// must not pull the user away from Weather/PC/Home if a response arrives after
// a tab switch. State still updates in the hidden Radio view.
bool radio_tab_active(void)
{
    rock_gui_view_mode_t view = gui_active_view();
    return view == VIEW_NOW_PLAYING || view == VIEW_CATALOG;
}

bool ensure_catalog_rows(void)
{
    if (s_catalog_rows) return true;
    s_catalog_rows = heap_caps_calloc(ROCK_GUI_MAX_STATIONS, sizeof(station_row_ui_t),
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_catalog_rows) {
        ESP_LOGE(TAG, "Failed to allocate s_catalog_rows in PSRAM");
        return false;
    }
    return true;
}

// UC-4: Accumulated station catalog in PSRAM + 20-row sliding window
rock_gui_station_item_t *s_catalog = NULL;
size_t s_catalog_count = 0;
char s_catalog_cursor[513] = {0};
size_t s_window_start = 0;
bool s_fetching_more = false;
bool s_load_more_error = false;
lv_timer_t *s_fetch_timer = NULL;
bool s_in_scroll_adjust = false;

// UC-5: Search results storage and state (allocated in PSRAM)
rock_gui_station_item_t *s_search_items = NULL;
size_t s_search_count = 0;
bool s_search_active = false;
int32_t s_catalog_saved_scroll_y = 0;
bool s_favourites_active = false;
bool gui_catalog_favourites_active(void) { return s_favourites_active; }
rock_gui_station_item_t *s_favourite_items = NULL;
size_t s_favourite_count, s_favourite_total, s_favourite_page;
bool s_favourite_fetching;
int32_t s_favourite_saved_scroll_y;

bool ensure_search_items(void)
{
    if (s_search_items) return true;
    s_search_items = heap_caps_calloc(ROCK_GUI_MAX_STATIONS, sizeof(rock_gui_station_item_t),
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_search_items) {
        ESP_LOGE(TAG, "Failed to allocate search items in PSRAM");
        return false;
    }
    return true;
}

bool ensure_favourite_items(void)
{
    if (s_favourite_items) return true;
    s_favourite_items = heap_caps_calloc(ROCK_GUI_MAX_STATIONS, sizeof(rock_gui_station_item_t),
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_favourite_items) {
        ESP_LOGE(TAG, "Failed to allocate favourite items in PSRAM");
        return false;
    }
    return true;
}

void on_fetch_timeout(lv_timer_t *timer)
{
    (void)timer;
    s_fetching_more = false;
    if (s_fetch_timer) {
        lv_timer_delete(s_fetch_timer);
        s_fetch_timer = NULL;
    }
    s_load_more_error = true;
    update_pill();
    if (s_pill_box) {
        lv_obj_scroll_to_view(s_pill_box, LV_ANIM_OFF);
    }
    ESP_LOGW(TAG, "Catalog fetch more timed out (15s), switched pill to error");
}

void gui_catalog_reset_fetching(void)
{
    if (s_fetch_timer) {
        lv_timer_delete(s_fetch_timer);
        s_fetch_timer = NULL;
    }
    s_fetching_more = false;
    s_load_more_error = false;
    if (s_pill_box) {
        lv_obj_add_flag(s_pill_box, LV_OBJ_FLAG_HIDDEN);
    }
}

void gui_catalog_load_more_error(void)
{
    if (s_fetch_timer) {
        lv_timer_delete(s_fetch_timer);
        s_fetch_timer = NULL;
    }
    s_fetching_more = false;
    s_load_more_error = true;
    update_pill();
    if (s_pill_box) {
        lv_obj_scroll_to_view(s_pill_box, LV_ANIM_OFF);
    }
    ESP_LOGW(TAG, "Catalog load-more error displayed in pill");
}

static bool ensure_catalog_buf(void)
{
    if (s_catalog) return true;
    s_catalog = heap_caps_malloc(ROCK_GUI_CATALOG_MAX_ACCUMULATED * sizeof(rock_gui_station_item_t),
                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_catalog) {
        ESP_LOGE(TAG, "Failed to allocate PSRAM for catalog (%u bytes)",
                 (unsigned)(ROCK_GUI_CATALOG_MAX_ACCUMULATED * sizeof(rock_gui_station_item_t)));
        return false;
    }
    return true;
}

void update_count_label(size_t count)
{
    if (!s_lbl_count) return;
    unsigned n = (unsigned)count;
    const char *form = "станций";
    if (n % 10 == 1 && n % 100 != 11) form = "станция";
    else if (n % 10 >= 2 && n % 10 <= 4 && (n % 100 < 12 || n % 100 > 14)) form = "станции";
    lv_label_set_text_fmt(s_lbl_count, "%u %s", n, form);
}

void update_pill(void)
{
    if (!s_pill_box || !s_lbl_pill) return;
    if (s_favourites_active) {
        lv_obj_add_flag(s_pill_box, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (s_search_active) {
        lv_obj_add_flag(s_pill_box, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (s_load_more_error) {
        lv_label_set_text(s_lbl_pill, ROCK_ICON_CROSS " Ошибка загрузки. Нажмите для повтора");
        lv_obj_set_style_bg_color(s_pill_box, lv_color_hex(0x3B1D1D), 0);
        lv_obj_set_style_border_color(s_pill_box, lv_color_hex(0x8B2E2E), 0);
        lv_obj_set_style_border_width(s_pill_box, 1, 0);
        lv_obj_set_style_text_color(s_lbl_pill, ROCK_COLOR_ERROR, 0);
        lv_obj_remove_flag(s_pill_box, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    lv_obj_set_style_bg_color(s_pill_box, ROCK_COLOR_PANEL, 0);
    lv_obj_set_style_border_width(s_pill_box, 0, 0);
    lv_obj_set_style_text_color(s_lbl_pill, ROCK_COLOR_MUTED, 0);

    if (s_fetching_more) {
        lv_label_set_text(s_lbl_pill, "Подгрузка...");
        lv_obj_remove_flag(s_pill_box, LV_OBJ_FLAG_HIDDEN);
    } else if (s_catalog_cursor[0] == '\0' || s_catalog_count >= ROCK_GUI_CATALOG_MAX_ACCUMULATED) {
        if (s_catalog_count > 0) {
            lv_label_set_text(s_lbl_pill, "Конец списка");
            lv_obj_remove_flag(s_pill_box, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_pill_box, LV_OBJ_FLAG_HIDDEN);
        }
    } else {
        lv_obj_add_flag(s_pill_box, LV_OBJ_FLAG_HIDDEN);
    }
}


void update_window_rows(void)
{
    if (s_favourites_active) {
        s_catalog_rows_count = s_favourite_count;
        if (s_favourite_items) {
            gui_station_rows_fill(s_catalog_rows, s_favourite_items, s_favourite_count, false);
        }
        return;
    }
    if (!s_catalog || s_catalog_count == 0) {
        gui_catalog_hide_rows();
        s_catalog_rows_count = 0;
        return;
    }
    if (s_window_start >= s_catalog_count) {
        s_window_start = (s_catalog_count > ROCK_GUI_MAX_STATIONS) ?
                         (s_catalog_count - ROCK_GUI_MAX_STATIONS) : 0;
    }
    size_t remaining = s_catalog_count - s_window_start;
    size_t visible_count = remaining > ROCK_GUI_MAX_STATIONS ? ROCK_GUI_MAX_STATIONS : remaining;
    s_catalog_rows_count = visible_count;
    gui_station_rows_fill(s_catalog_rows, &s_catalog[s_window_start], visible_count, false);
}

void gui_catalog_clear(void)
{
    s_favourites_active = false;
    if (s_favourite_chip) lv_obj_set_style_bg_color(s_favourite_chip, ROCK_COLOR_PANEL_2, 0);
    s_favourite_fetching = false;
    gui_catalog_reset_fetching();
    gui_catalog_search_busy(false);
    s_catalog_count = 0;
    s_window_start = 0;
    s_catalog_cursor[0] = '\0';
    s_search_count = 0;
    s_search_active = false;
    s_catalog_saved_scroll_y = 0;
    s_load_more_error = false;
    s_catalog_rows_count = 0;
    if (s_search_items) {
        memset(s_search_items, 0, ROCK_GUI_MAX_STATIONS * sizeof(rock_gui_station_item_t));
    }
    if (s_catalog) {
        free(s_catalog);
        s_catalog = NULL;
    }
    if (s_kb_catalog) {
        lv_obj_add_flag(s_kb_catalog, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_list_catalog) {
        lv_obj_remove_flag(s_list_catalog, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_pill_box) {
        lv_obj_add_flag(s_pill_box, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_lbl_count) {
        lv_label_set_text(s_lbl_count, "");
    }
    if (s_btn_back) {
        lv_label_set_text(lv_obj_get_child(s_btn_back, 0), ROCK_ICON_ARROW_LEFT " Плеер");
    }
    if (s_ta_query) {
        lv_textarea_set_text(s_ta_query, "");
    }
}

void gui_catalog_begin(const rock_gui_station_item_t *items, size_t count, const char *next_cursor)
{
    gui_catalog_reset_fetching();
    gui_catalog_search_busy(false);
    s_load_more_error = false;

    if (!ensure_catalog_buf()) return;

    s_catalog_count = 0;
    s_window_start = 0;

    for (size_t i = 0; i < count && s_catalog_count < ROCK_GUI_CATALOG_MAX_ACCUMULATED; i++) {
        s_catalog[s_catalog_count++] = items[i];
    }

    if (next_cursor && next_cursor[0]) {
        strncpy(s_catalog_cursor, next_cursor, sizeof(s_catalog_cursor) - 1);
        s_catalog_cursor[sizeof(s_catalog_cursor) - 1] = '\0';
    } else {
        s_catalog_cursor[0] = '\0';
    }

    if (s_favourites_active) {
        update_pill();
        return;
    }
    s_search_active = false;
    if (s_btn_back) {
        lv_label_set_text(lv_obj_get_child(s_btn_back, 0), ROCK_ICON_ARROW_LEFT " Плеер");
    }
    if (s_ta_query) {
        lv_textarea_set_text(s_ta_query, "");
    }

    update_window_rows();
    if (s_list_catalog) {
        s_in_scroll_adjust = true;
        lv_obj_scroll_to_y(s_list_catalog, 0, LV_ANIM_OFF);
        s_in_scroll_adjust = false;
    }

    update_count_label(s_catalog_count);
    update_pill();

    if (radio_tab_active()) {
        gui_overlay_hide();
        gui_switch_view(VIEW_CATALOG);
        if (s_catalog_count == 0) {
            gui_overlay_set(GUI_OVERLAY_EMPTY, "Каталог пуст", "Список станций на сервере пуст", true);
        }
    }
}

void gui_catalog_append(const rock_gui_station_item_t *items, size_t count, const char *next_cursor)
{
    gui_catalog_reset_fetching();
    gui_catalog_search_busy(false);
    s_load_more_error = false;

    if (!ensure_catalog_buf()) return;

    size_t old_count = s_catalog_count;

    // Deduplicate by id and append
    for (size_t i = 0; i < count; i++) {
        bool exists = false;
        for (size_t j = 0; j < s_catalog_count; j++) {
            if (strcmp(s_catalog[j].id, items[i].id) == 0) {
                exists = true;
                break;
            }
        }
        if (!exists && s_catalog_count < ROCK_GUI_CATALOG_MAX_ACCUMULATED) {
            s_catalog[s_catalog_count++] = items[i];
        }
    }

    if (next_cursor && next_cursor[0]) {
        strncpy(s_catalog_cursor, next_cursor, sizeof(s_catalog_cursor) - 1);
        s_catalog_cursor[sizeof(s_catalog_cursor) - 1] = '\0';
    } else {
        s_catalog_cursor[0] = '\0';
    }

    ESP_LOGI(TAG, "Catalog append: +%u items (total %u), cursor='%s'",
             (unsigned)(s_catalog_count - old_count), (unsigned)s_catalog_count,
             s_catalog_cursor);

    if (s_favourites_active) {
        update_pill();
        return;
    }
    s_search_active = false;
    if (s_btn_back) {
        lv_label_set_text(lv_obj_get_child(s_btn_back, 0), ROCK_ICON_ARROW_LEFT " Плеер");
    }

    // If visible window was at or near the tail of the old list, advance to show the new page
    if (s_window_start + ROCK_GUI_MAX_STATIONS >= old_count && s_catalog_count > old_count) {
        s_window_start = old_count;
        if (s_window_start >= s_catalog_count && s_catalog_count > 0) {
            s_window_start = (s_catalog_count > ROCK_GUI_MAX_STATIONS) ?
                             (s_catalog_count - ROCK_GUI_MAX_STATIONS) : 0;
        }
        update_window_rows();
        if (s_list_catalog) {
            s_in_scroll_adjust = true;
            lv_obj_scroll_to_y(s_list_catalog, 0, LV_ANIM_OFF);
            s_in_scroll_adjust = false;
        }
    } else {
        update_window_rows();
    }

    update_count_label(s_catalog_count);
    update_pill();

    if (radio_tab_active()) {
        gui_overlay_hide();
        gui_switch_view(VIEW_CATALOG);
    }
}

bool gui_catalog_is_search_active(void)
{
    return s_search_active;
}

// Whether the view still holds anything worth returning to: accumulated
// browse pages or an active search. Stale clears wipe both, so an empty
// answer also means "a browse refresh is needed on next entry".
bool gui_catalog_has_content(void)
{
    return s_catalog_count > 0 || s_search_active || s_favourites_active;
}

void gui_catalog_set_rows(const rock_gui_station_item_t *items, size_t count, bool search_results)
{
    if (search_results) {
        gui_catalog_set_search_results(items, count);
    } else {
        gui_catalog_begin(items, count, NULL);
    }
}

void gui_catalog_hide_rows(void)
{
    if (!s_catalog_rows) return;
    for (size_t i = 0; i < ROCK_GUI_MAX_STATIONS; i++) {
        lv_obj_add_flag(s_catalog_rows[i].row, LV_OBJ_FLAG_HIDDEN);
    }
}

station_row_ui_t *gui_catalog_rows(void)
{
    ensure_catalog_rows();
    return s_catalog_rows;
}

size_t gui_catalog_rows_count(void)
{
    return s_catalog_rows_count;
}
