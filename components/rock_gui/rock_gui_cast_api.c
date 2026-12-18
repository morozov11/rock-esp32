// Public Cast output/menu API wrappers, split out of rock_gui.c.

#include "rock_gui_state_internal.h"
#include "rock_gui_internal.h"
#include "rock_player.h"

#include "esp_lvgl_port.h"

#include <string.h>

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
