// Modal state overlay (former show_loading/empty/offline/error quartet),
// split out of rock_gui_widgets.c so the shared widget helpers and the
// overlay lifecycle stay focused on their own state.

#include "rock_gui_internal.h"
#include "rock_ui_tokens.h"
#include "rock_fonts.h"

#include <string.h>

// ----------------------------------------------------------- state overlay ---

static lv_obj_t *s_overlay = NULL;
static lv_obj_t *s_overlay_card = NULL;
static lv_obj_t *s_overlay_spinner = NULL;
static lv_obj_t *s_overlay_icon_circle = NULL;
static lv_obj_t *s_overlay_icon = NULL;
static lv_obj_t *s_overlay_title = NULL;
static lv_obj_t *s_overlay_desc = NULL;
static lv_obj_t *s_overlay_btn1 = NULL;
static lv_obj_t *s_overlay_btn2 = NULL;

static void on_overlay_retry_click(lv_event_t *e)
{
    (void)e;
    rock_gui_dismiss_state();
    gui_enqueue_event(ROCK_UI_EVT_RETRY, NULL, 0);
}

static void on_overlay_back_click(lv_event_t *e)
{
    (void)e;
    rock_gui_dismiss_state();
    // A session drop no longer wipes the catalog: when cached rows (and an
    // active search) are still behind this overlay, Back just reveals them
    // instead of resetting the view or leaving the screen.
    if (gui_active_view() == VIEW_CATALOG && !gui_catalog_has_content()) {
        gui_switch_view(VIEW_NOW_PLAYING);
    }
}

void gui_overlay_build(lv_obj_t *parent)
{
    s_overlay = lv_obj_create(parent);
    lv_obj_remove_style_all(s_overlay);
    lv_obj_set_size(s_overlay, 800, 326);
    lv_obj_set_pos(s_overlay, 0, 0);
    lv_obj_set_style_bg_color(s_overlay, ROCK_COLOR_BG, 0);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_90, 0);
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);

    s_overlay_card = lv_obj_create(s_overlay);
    lv_obj_remove_style_all(s_overlay_card);
    lv_obj_set_size(s_overlay_card, 520, 260);
    lv_obj_center(s_overlay_card);
    lv_obj_set_style_bg_color(s_overlay_card, ROCK_COLOR_PANEL, 0);
    lv_obj_set_style_bg_opa(s_overlay_card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_overlay_card, ROCK_COLOR_BORDER_SUBTLE, 0);
    lv_obj_set_style_border_width(s_overlay_card, 1, 0);
    lv_obj_set_style_radius(s_overlay_card, ROCK_RADIUS_PANEL, 0);
    lv_obj_set_flex_flow(s_overlay_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_overlay_card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(s_overlay_card, 20, 0);
    lv_obj_set_style_pad_row(s_overlay_card, 14, 0);

    s_overlay_spinner = lv_spinner_create(s_overlay_card);
    lv_obj_set_size(s_overlay_spinner, 56, 56);
    lv_obj_set_style_arc_width(s_overlay_spinner, 4, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_overlay_spinner, 4, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(s_overlay_spinner, true, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_overlay_spinner, ROCK_COLOR_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_overlay_spinner, ROCK_COLOR_PANEL_2, LV_PART_MAIN);

    s_overlay_icon_circle = lv_obj_create(s_overlay_card);
    lv_obj_remove_style_all(s_overlay_icon_circle);
    lv_obj_set_size(s_overlay_icon_circle, 56, 56);
    lv_obj_set_style_radius(s_overlay_icon_circle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_overlay_icon_circle, ROCK_COLOR_PANEL_2, 0);
    lv_obj_set_style_bg_opa(s_overlay_icon_circle, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_overlay_icon_circle, ROCK_COLOR_BORDER, 0);
    lv_obj_set_style_border_width(s_overlay_icon_circle, 1, 0);
    lv_obj_add_flag(s_overlay_icon_circle, LV_OBJ_FLAG_HIDDEN);

    s_overlay_icon = lv_label_create(s_overlay_icon_circle);
    lv_label_set_text(s_overlay_icon, ROCK_ICON_BOLT);
    lv_obj_set_style_text_font(s_overlay_icon, &font_inter_24, 0);
    lv_obj_set_style_text_color(s_overlay_icon, ROCK_COLOR_WARN, 0);
    lv_obj_center(s_overlay_icon);

    s_overlay_title = lv_label_create(s_overlay_card);
    lv_label_set_text(s_overlay_title, "Загрузка...");
    lv_obj_set_style_text_font(s_overlay_title, &font_inter_18, 0);
    lv_obj_set_style_text_color(s_overlay_title, ROCK_COLOR_FG, 0);

    s_overlay_desc = lv_label_create(s_overlay_card);
    lv_label_set_text(s_overlay_desc, "Пожалуйста, подождите");
    lv_obj_set_style_text_font(s_overlay_desc, &font_inter_14, 0);
    lv_obj_set_style_text_color(s_overlay_desc, ROCK_COLOR_MUTED, 0);

    lv_obj_t *btn_box = lv_obj_create(s_overlay_card);
    lv_obj_remove_style_all(btn_box);
    lv_obj_set_size(btn_box, LV_SIZE_CONTENT, 48);
    lv_obj_set_flex_flow(btn_box, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(btn_box, 12, 0);

    s_overlay_btn1 = gui_make_button(btn_box, 176, 48, "Повторить",
                                     &font_inter_14, on_overlay_retry_click, NULL);
    lv_obj_set_style_bg_color(s_overlay_btn1, ROCK_COLOR_ACCENT, 0);
    lv_obj_set_style_radius(s_overlay_btn1, 10, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(s_overlay_btn1, 0), ROCK_COLOR_WHITE, 0);

    s_overlay_btn2 = gui_make_button(btn_box, 176, 48, "Назад",
                                     &font_inter_14, on_overlay_back_click, NULL);
    lv_obj_set_style_radius(s_overlay_btn2, 10, 0);

    lv_obj_add_flag(btn_box, LV_OBJ_FLAG_HIDDEN);
}

void gui_overlay_set(gui_overlay_kind_t kind, const char *title, const char *desc,
                     bool show_buttons)
{
    if (!s_overlay) return;

    // Per-kind presentation, unified from the former quartet. Note the
    // deliberate title/desc asymmetry: error keeps a fixed title and routes
    // the message to desc; the other kinds do the opposite. Icon colors are
    // raw hex: lv_color_hex() is not a constant expression here.
    static const struct {
        bool spinner;
        bool icon;
        const char *icon_text;
        uint32_t icon_color_hex;
        const char *default_title;
        const char *default_desc;
    } kinds[] = {
        [GUI_OVERLAY_LOADING] = { .spinner = true,  .icon = false,
            .default_title = "Загрузка...",
            .default_desc = "Пожалуйста, подождите" },
        [GUI_OVERLAY_EMPTY] = { .spinner = false, .icon = false,
            .default_title = "Ничего не найдено",
            .default_desc = "Попробуйте изменить поисковый запрос" },
        [GUI_OVERLAY_OFFLINE] = { .spinner = false, .icon = true,
            .icon_text = ROCK_ICON_BOLT, .icon_color_hex = 0xFFAA00,
            .default_title = "Сервер недоступен",
            .default_desc = "Проверьте сеть. Управление плеером доступно." },
        [GUI_OVERLAY_ERROR] = { .spinner = false, .icon = true,
            .icon_text = ROCK_ICON_CROSS, .icon_color_hex = 0xE05353,
            .default_title = "Ошибка воспроизведения",
            .default_desc = "Поток станции временно недоступен" },
    };
    const typeof(kinds[0]) *k = &kinds[kind];

    if (s_overlay_card) {
        lv_obj_set_height(s_overlay_card, kind == GUI_OVERLAY_ERROR ? 280 : 260);
    }
    if (s_overlay_spinner) {
        if (k->spinner) lv_obj_remove_flag(s_overlay_spinner, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_overlay_spinner, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_overlay_icon_circle) {
        if (k->icon) {
            lv_label_set_text(s_overlay_icon, k->icon_text);
            lv_obj_set_style_text_color(s_overlay_icon, lv_color_hex(k->icon_color_hex), 0);
            lv_obj_remove_flag(s_overlay_icon_circle, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_overlay_icon_circle, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (s_overlay_title) lv_label_set_text(s_overlay_title, title ? title : k->default_title);
    if (s_overlay_desc) {
        if (desc) {
            lv_label_set_text(s_overlay_desc, desc);
        } else if (title && !strcmp(title, "Каталог пуст")) {
            lv_label_set_text(s_overlay_desc, "Список станций на сервере пуст");
        } else {
            lv_label_set_text(s_overlay_desc, k->default_desc);
        }
    }
    if (s_overlay_btn1) {
        if (show_buttons) lv_obj_remove_flag(lv_obj_get_parent(s_overlay_btn1), LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(lv_obj_get_parent(s_overlay_btn1), LV_OBJ_FLAG_HIDDEN);
    }

    lv_obj_remove_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
}

void gui_overlay_hide(void)
{
    if (!s_overlay) return;
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
}

bool gui_overlay_trigger(const char *action)
{
    if (!s_overlay || lv_obj_has_flag(s_overlay, LV_OBJ_FLAG_HIDDEN)) return false;
    if (!strcmp(action, "RETRY")) {
        if (s_overlay_btn1) lv_obj_send_event(s_overlay_btn1, LV_EVENT_CLICKED, NULL);
        return true;
    }
    if (!strcmp(action, "BACK")) {
        if (s_overlay_btn2) lv_obj_send_event(s_overlay_btn2, LV_EVENT_CLICKED, NULL);
        return true;
    }
    return false;
}
