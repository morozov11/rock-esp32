// Dashboard view dispatcher for the Weather (DASH-05), PC (DASH-06) and Home
// (DASH-07) tabs. Each screen lives in its own views_*/apply/format module and
// receives every published dashboard model, so content updates even when the
// coarse transport state does not change. No network or blocking work happens
// here.

#include "rock_gui_internal.h"

void gui_dashboard_views_apply_state(const rock_gui_dashboard_model_t *state)
{
    if (!state) return;
    // Content can change while the coarse transport state stays READY, so the
    // whole model is applied on every publish (publishes happen only when the
    // Rust client's UI-visible revision changes).
    gui_weather_apply_state(state);
    gui_pc_apply_state(state);
    gui_home_apply_state(state);
}
