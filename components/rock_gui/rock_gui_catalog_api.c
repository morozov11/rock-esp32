// Public catalog/favourites API wrappers (LVGL lock + state flags),
// split out of rock_gui.c.

#include "rock_gui_state_internal.h"
#include "rock_gui_internal.h"
#include "rock_ui_tokens.h"

#include "esp_lvgl_port.h"

#include <string.h>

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
