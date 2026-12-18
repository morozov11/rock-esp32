// Catalog serial-trigger dispatch and scroll pagination callbacks,
// split out of rock_gui_views_catalog.c.

#include "rock_gui_internal.h"
#include "rock_gui_catalog_internal.h"
#include "rock_ui_tokens.h"

#include <string.h>
#include <esp_log.h>

static const char *TAG = "rock_gui_cat";

void on_catalog_list_scrolled(lv_event_t *e)
{
    (void)e;
    if (s_in_scroll_adjust) return;
    if (s_favourites_active) {
        if (s_favourite_fetching) return;
        if (lv_obj_get_scroll_bottom(s_list_catalog) <= ROCK_GUI_CATALOG_SCROLL_THRESHOLD &&
            s_favourite_page * 10 + ROCK_GUI_MAX_STATIONS < s_favourite_total) {
            s_favourite_fetching = true;
            gui_enqueue_event(ROCK_UI_EVT_FAVOURITES_PAGE, NULL, (int16_t)(s_favourite_page + 1));
        } else if (lv_obj_get_scroll_top(s_list_catalog) <= ROCK_GUI_CATALOG_SCROLL_THRESHOLD &&
                   s_favourite_page > 0) {
            s_favourite_fetching = true;
            gui_enqueue_event(ROCK_UI_EVT_FAVOURITES_PAGE, NULL, (int16_t)(s_favourite_page - 1));
        }
        return;
    }
    if (s_search_active) return;
    if (!s_catalog || s_catalog_count == 0) return;

    int32_t bottom = lv_obj_get_scroll_bottom(s_list_catalog);
    int32_t top = lv_obj_get_scroll_top(s_list_catalog);
    int32_t scroll_y = lv_obj_get_scroll_y(s_list_catalog);

    // Near bottom edge of current window:
    if (bottom <= ROCK_GUI_CATALOG_SCROLL_THRESHOLD) {
        if (s_window_start + ROCK_GUI_MAX_STATIONS < s_catalog_count) {
            size_t step = 10;
            if (s_window_start + ROCK_GUI_MAX_STATIONS + step > s_catalog_count) {
                step = s_catalog_count - (s_window_start + ROCK_GUI_MAX_STATIONS);
            }
            if (step > 0) {
                s_in_scroll_adjust = true;
                s_window_start += step;
                update_window_rows();
                int32_t new_y = scroll_y - (int32_t)(step * ROCK_GUI_CATALOG_ROW_STRIDE_Y);
                if (new_y < 0) new_y = 0;
                lv_obj_scroll_to_y(s_list_catalog, new_y, LV_ANIM_OFF);
                s_in_scroll_adjust = false;
            }
        } else if (s_catalog_cursor[0] != '\0' && !s_fetching_more && !s_load_more_error) {
            s_fetching_more = true;
            update_pill();
            if (s_fetch_timer) lv_timer_delete(s_fetch_timer);
            s_fetch_timer = lv_timer_create(on_fetch_timeout, 15000, NULL);
            ESP_LOGI(TAG, "Scrolled to end, requesting browse with cursor='%s'", s_catalog_cursor);
            gui_enqueue_event(ROCK_UI_EVT_CATALOG_BROWSE, s_catalog_cursor, 0);
        }
    } else if (top <= ROCK_GUI_CATALOG_SCROLL_THRESHOLD) {
        // Near top edge of current window:
        if (s_window_start > 0) {
            size_t step = 10;
            if (step > s_window_start) {
                step = s_window_start;
            }
            if (step > 0) {
                s_in_scroll_adjust = true;
                s_window_start -= step;
                update_window_rows();
                int32_t new_y = scroll_y + (int32_t)(step * ROCK_GUI_CATALOG_ROW_STRIDE_Y);
                lv_obj_scroll_to_y(s_list_catalog, new_y, LV_ANIM_OFF);
                s_in_scroll_adjust = false;
            }
        }
    }
}

static bool trigger_favourites(const char *action)
{
    if (!strcmp(action, "FAVOURITES")) {
        gui_switch_view(VIEW_CATALOG);
        on_favourite_chip_click(NULL);
        return true;
    }
    if (!strcmp(action, "FAVOURITES_BOTTOM") && s_favourites_active && s_list_catalog) {
        lv_obj_scroll_to_y(s_list_catalog,
                           lv_obj_get_scroll_y(s_list_catalog) + lv_obj_get_scroll_bottom(s_list_catalog),
                           LV_ANIM_OFF);
        on_catalog_list_scrolled(NULL);
        return true;
    }
    if (!strcmp(action, "FAVOURITES_TOP") && s_favourites_active && s_list_catalog) {
        lv_obj_scroll_to_y(s_list_catalog, 0, LV_ANIM_OFF);
        on_catalog_list_scrolled(NULL);
        return true;
    }
    return false;
}

static bool trigger_search(const char *action)
{
    if (!strcmp(action, "CANCEL") || !strcmp(action, "SEARCH_CLEAR")) {
        gui_switch_view(VIEW_CATALOG);
        gui_catalog_exit_search();
        return true;
    }
    if (!strcmp(action, "BACK")) {
        // Mirror of the back pill: fold an open keyboard, otherwise leave
        // for the player — the search state survives both.
        gui_switch_view(VIEW_CATALOG);
        if (s_kb_catalog && !lv_obj_has_flag(s_kb_catalog, LV_OBJ_FLAG_HIDDEN)) {
            gui_catalog_fold_keyboard();
            return true;
        }
        gui_switch_view(VIEW_NOW_PLAYING);
        return true;
    }
    if (!strcmp(action, "SEARCH")) {
        gui_catalog_begin_edit();
        gui_switch_view(VIEW_CATALOG);
        return true;
    }
    if (!strncmp(action, "SEARCH:", 7)) {
        gui_switch_view(VIEW_CATALOG);
        if (!s_search_active && s_list_catalog) {
            s_catalog_saved_scroll_y = lv_obj_get_scroll_y(s_list_catalog);
        }
        s_search_active = true;
        lv_textarea_set_text(s_ta_query, action + 7);
        lv_obj_send_event(s_kb_catalog, LV_EVENT_READY, NULL);
        return true;
    }
    return false;
}

static bool trigger_retry(const char *action)
{
    if (strcmp(action, "RETRY") != 0 || !s_load_more_error) {
        return false;
    }
    ESP_LOGI(TAG, "RETRY trigger in load-more error state, cursor='%s'", s_catalog_cursor);
    s_load_more_error = false;
    if (s_catalog_cursor[0] != '\0') {
        s_fetching_more = true;
        update_pill();
        if (s_fetch_timer) lv_timer_delete(s_fetch_timer);
        s_fetch_timer = lv_timer_create(on_fetch_timeout, 15000, NULL);
        gui_enqueue_event(ROCK_UI_EVT_CATALOG_BROWSE, s_catalog_cursor, 0);
    } else {
        update_pill();
    }
    return true;
}

static bool trigger_loadmore(const char *action)
{
    if (strcmp(action, "LOADMORE") != 0) {
        return false;
    }
    if (s_search_active) {
        ESP_LOGI(TAG, "LOADMORE ignored in search mode");
        return true;
    }
    gui_switch_view(VIEW_CATALOG);
    s_load_more_error = false;
    // If there are already accumulated stations beyond the window, advance window:
    if (s_window_start + ROCK_GUI_MAX_STATIONS < s_catalog_count) {
        s_window_start += ROCK_GUI_MAX_STATIONS;
        update_window_rows();
        if (s_list_catalog) {
            s_in_scroll_adjust = true;
            lv_obj_scroll_to_y(s_list_catalog, 0, LV_ANIM_OFF);
            s_in_scroll_adjust = false;
        }
        update_pill();
        ESP_LOGI(TAG, "LOADMORE advanced window to start=%u (count=%u)",
                 (unsigned)s_window_start, (unsigned)s_catalog_count);
        return true;
    }
    if (s_fetching_more) {
        ESP_LOGI(TAG, "LOADMORE ignored: fetch already in progress");
        return true;
    }
    if (s_catalog_cursor[0] != '\0') {
        s_fetching_more = true;
        update_pill();
        if (s_fetch_timer) lv_timer_delete(s_fetch_timer);
        s_fetch_timer = lv_timer_create(on_fetch_timeout, 15000, NULL);
        ESP_LOGI(TAG, "LOADMORE requesting browse with cursor='%s'", s_catalog_cursor);
        gui_enqueue_event(ROCK_UI_EVT_CATALOG_BROWSE, s_catalog_cursor, 0);
        return true;
    }
    ESP_LOGI(TAG, "LOADMORE ignored: cursor empty (stn count=%u)", (unsigned)s_catalog_count);
    return true;
}

bool gui_catalog_trigger(const char *action)
{
    if (trigger_favourites(action)) return true;
    if (trigger_search(action)) return true;
    if (trigger_retry(action)) return true;
    return trigger_loadmore(action);
}
