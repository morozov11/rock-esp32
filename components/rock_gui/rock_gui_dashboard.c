// GUI-owned storage for the bounded DASH-03 dashboard state/model.
// The Rust session task publishes complete fixed-size snapshots through
// rock_gui_update_dashboard(); this file copies them under the LVGL lock into
// a single one-time PSRAM allocation, so repeated refreshes and failures never
// grow memory. DASH-05..07 screens read the stored model from the LVGL task.

#include "rock_gui.h"
#include "rock_gui_internal.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"

#include <string.h>

static const char *TAG = "rock-gui";
static rock_gui_dashboard_model_t *s_dashboard_state = NULL;

bool rock_gui_update_dashboard(const rock_gui_dashboard_model_t *state)
{
    if (!state) return false;
    if (!lvgl_port_lock(500)) return false;
    if (!s_dashboard_state) {
        s_dashboard_state = heap_caps_calloc(1, sizeof(*s_dashboard_state),
                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_dashboard_state) {
            ESP_LOGE(TAG, "Dashboard state allocation failed");
        }
    }
    if (s_dashboard_state) {
        memcpy(s_dashboard_state, state, sizeof(*s_dashboard_state));
    }
    gui_dashboard_views_apply_state(state);
    lvgl_port_unlock();
    return true;
}

const rock_gui_dashboard_model_t *gui_dashboard_state_locked(void)
{
    return s_dashboard_state;
}
