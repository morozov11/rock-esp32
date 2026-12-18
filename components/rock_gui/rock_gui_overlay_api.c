// Public state-overlay / catalog status API wrappers, split out of
// rock_gui.c. Radio-tab gating keeps async responses from covering the
// non-Radio dashboard tabs.

#include "rock_gui_state_internal.h"
#include "rock_gui_internal.h"

#include "esp_lvgl_port.h"

#include <string.h>

void rock_gui_show_radio_overlay(rock_gui_radio_overlay_kind_t kind, const char *message)
{
    if (!lvgl_port_lock(500)) return;
    if (gui_radio_tab_active_locked()) {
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
