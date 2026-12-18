// Catalog search results and favourites pages, split out of the catalog
// view: rows replacement, exit-search restore path and favourites paging.

#include "rock_gui_internal.h"
#include "rock_gui_catalog_internal.h"
#include "rock_ui_tokens.h"
#include "rock_fonts.h"

#include <string.h>
#include <esp_log.h>

static const char *TAG = "rock_gui_cat";

void gui_catalog_set_search_results(const rock_gui_station_item_t *items, size_t count)
{
    if (!ensure_search_items()) return;
    if (s_favourites_active) {
        s_search_count = count > ROCK_GUI_MAX_STATIONS ? ROCK_GUI_MAX_STATIONS : count;
        if (s_search_count && items) memcpy(s_search_items, items, s_search_count * sizeof(*items));
        return;
    }
    if (!s_search_active && s_list_catalog) {
        s_catalog_saved_scroll_y = lv_obj_get_scroll_y(s_list_catalog);
    }
    s_search_active = true;
    gui_catalog_reset_fetching();
    gui_catalog_search_busy(false);
    s_load_more_error = false;

    s_search_count = count > ROCK_GUI_MAX_STATIONS ? ROCK_GUI_MAX_STATIONS : count;
    for (size_t i = 0; i < s_search_count; i++) {
        s_search_items[i] = items[i];
    }
    s_catalog_rows_count = s_search_count;

    gui_station_rows_fill(s_catalog_rows, s_search_items, s_search_count, true);

    if (s_pill_box) {
        lv_obj_add_flag(s_pill_box, LV_OBJ_FLAG_HIDDEN);
    }

    update_count_label(s_search_count);

    // Back means "to the player" in every catalog state now, so the pill
    // keeps the same label in search mode (✕ is the search reset).
    if (s_btn_back) {
        lv_label_set_text(lv_obj_get_child(s_btn_back, 0), ROCK_ICON_ARROW_LEFT " Плеер");
    }

    if (s_kb_catalog) lv_obj_add_flag(s_kb_catalog, LV_OBJ_FLAG_HIDDEN);
    if (s_list_catalog) {
        lv_obj_remove_flag(s_list_catalog, LV_OBJ_FLAG_HIDDEN);
        s_in_scroll_adjust = true;
        lv_obj_scroll_to_y(s_list_catalog, 0, LV_ANIM_OFF);
        s_in_scroll_adjust = false;
    }

    if (radio_tab_active()) {
        gui_overlay_hide();
        gui_switch_view(VIEW_CATALOG);
        if (s_search_count == 0) {
            gui_overlay_set(GUI_OVERLAY_EMPTY, "Ничего не найдено", "Попробуйте изменить поисковый запрос", true);
        }
    }
}

void gui_catalog_exit_search(void)
{
    if (s_favourites_active) {
        s_favourites_active = false;
        show_previous_rows();
    }
    gui_catalog_search_busy(false);
    s_load_more_error = false;
    if (s_kb_catalog) lv_obj_add_flag(s_kb_catalog, LV_OBJ_FLAG_HIDDEN);
    if (s_list_catalog) lv_obj_remove_flag(s_list_catalog, LV_OBJ_FLAG_HIDDEN);

    if (s_ta_query) {
        lv_textarea_set_text(s_ta_query, "");
    }

    if (s_btn_back) {
        lv_label_set_text(lv_obj_get_child(s_btn_back, 0), ROCK_ICON_ARROW_LEFT " Плеер");
    }

    gui_overlay_hide();

    if (!s_search_active) {
        return;
    }
    s_search_active = false;

    if (s_catalog_count == 0) {
        gui_catalog_hide_rows();
        s_catalog_rows_count = 0;
        update_count_label(0);
        update_pill();
        return;
    }

    // Refill rows from accumulated catalog slice
    update_window_rows();

    // Restore count label
    update_count_label(s_catalog_count);

    // Restore pill
    update_pill();

    // Restore scroll position
    if (s_list_catalog) {
        s_in_scroll_adjust = true;
        lv_obj_scroll_to_y(s_list_catalog, s_catalog_saved_scroll_y, LV_ANIM_OFF);
        s_in_scroll_adjust = false;
    }
}

void show_previous_rows(void)
{
    lv_obj_set_style_bg_color(s_favourite_chip, ROCK_COLOR_PANEL_2, 0);
    s_favourite_fetching = false;
    gui_overlay_hide();
    if (s_search_active) {
        s_catalog_rows_count = s_search_count;
        if (s_search_items) {
            gui_station_rows_fill(s_catalog_rows, s_search_items, s_search_count, false);
        }
        update_count_label(s_search_count);
    } else {
        update_window_rows();
        update_count_label(s_catalog_count);
    }
    update_pill();
    if (s_list_catalog) {
        s_in_scroll_adjust = true;
        lv_obj_scroll_to_y(s_list_catalog, s_favourite_saved_scroll_y, LV_ANIM_OFF);
        s_in_scroll_adjust = false;
    }
}

void gui_catalog_set_favourite_page(const rock_gui_station_item_t *items, size_t count,
                                     size_t total, size_t page)
{
    if (!s_favourites_active || !ensure_favourite_items()) return;
    size_t old_page = s_favourite_page;
    bool first_window = s_favourite_count == 0;
    bool shifted = !first_window && old_page != page;
    int32_t scroll_y = s_list_catalog ? lv_obj_get_scroll_y(s_list_catalog) : 0;
    s_favourite_count = count > ROCK_GUI_MAX_STATIONS ? ROCK_GUI_MAX_STATIONS : count;
    s_favourite_total = total;
    s_favourite_page = page;
    s_favourite_fetching = false;
    if (s_favourite_count && items) memcpy(s_favourite_items, items, s_favourite_count * sizeof(*items));
    lv_obj_set_style_bg_color(s_favourite_chip, ROCK_COLOR_GOLD_STAR, 0);
    update_window_rows();
    update_count_label(total);
    update_pill();
    if (s_list_catalog) {
        s_in_scroll_adjust = true;
        int32_t new_y = first_window ? 0 : shifted ? scroll_y +
                        ((int32_t)old_page - (int32_t)page) * 10 * ROCK_GUI_CATALOG_ROW_STRIDE_Y :
                        scroll_y;
        if (new_y < 0) new_y = 0;
        lv_obj_scroll_to_y(s_list_catalog, new_y, LV_ANIM_OFF);
        s_in_scroll_adjust = false;
    }
    if (gui_active_view() == VIEW_CATALOG) gui_overlay_hide();
    if (first_window || shifted) {
        ESP_LOGI(TAG, "Favourites page=%u rows=%u total=%u scroll_y=%ld", (unsigned)page,
                 (unsigned)count, (unsigned)total, (long)lv_obj_get_scroll_y(s_list_catalog));
    }
    if (!total && gui_active_view() == VIEW_CATALOG) {
        gui_overlay_set(GUI_OVERLAY_EMPTY, "Избранное пусто", "Добавьте станцию звёздочкой", false);
    }
}
