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

#include <stdatomic.h>
#include <string.h>

static const char *TAG = "rock-gui";
static rock_gui_dashboard_model_t *s_dashboard_state = NULL;
// Serial diagnostic fixtures pin the captured state so a live session update
// cannot race a golden screenshot. Normal firmware never sets this flag.
static atomic_bool s_debug_hold = false;

static bool dashboard_commit_locked(const rock_gui_dashboard_model_t *state)
{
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
    return true;
}

bool rock_gui_update_dashboard(const rock_gui_dashboard_model_t *state)
{
    if (!state) return false;
    if (atomic_load_explicit(&s_debug_hold, memory_order_relaxed)) return true;
    if (!lvgl_port_lock(500)) return false;
    bool applied = dashboard_commit_locked(state);
    lvgl_port_unlock();
    return applied;
}

bool gui_dashboard_debug_publish(const rock_gui_dashboard_model_t *state)
{
    if (!state) return false;
    if (!lvgl_port_lock(500)) return false;
    atomic_store_explicit(&s_debug_hold, true, memory_order_relaxed);
    bool applied = dashboard_commit_locked(state);
    lvgl_port_unlock();
    return applied;
}

const rock_gui_dashboard_model_t *gui_dashboard_state_locked(void)
{
    return s_dashboard_state;
}
