// Catalog view UI: widget construction, event callbacks, show/hide and
// edit/keyboard transitions. Data/state logic lives in the sibling catalog
// modules; see rock_gui_catalog_internal.h for shared state.

#include "rock_gui_internal.h"
#include "rock_gui_catalog_internal.h"
#include "rock_ui_tokens.h"
#include "rock_fonts.h"

#include <string.h>
#include <esp_log.h>

static const char *TAG = "rock_gui_cat";

lv_obj_t *s_view_catalog = NULL;
lv_obj_t *s_btn_back = NULL;
lv_obj_t *s_ta_query = NULL;
lv_obj_t *s_lbl_count = NULL;
lv_obj_t *s_kb_catalog = NULL;
lv_obj_t *s_list_catalog = NULL;
lv_obj_t *s_pill_box = NULL;
lv_obj_t *s_lbl_pill = NULL;
lv_obj_t *s_loupe = NULL;
lv_obj_t *s_search_spinner = NULL;
lv_obj_t *s_mic = NULL;
station_row_ui_t *s_catalog_rows = NULL;
size_t s_catalog_rows_count = 0;
lv_obj_t *s_favourite_chip = NULL;

void gui_catalog_set_favourite_total(size_t total)
{
    s_favourite_total = total;
    if (s_favourite_chip) {
        lv_label_set_text_fmt(lv_obj_get_child(s_favourite_chip, 0),
                              "* Избранное (%u)", (unsigned)total);
    }
}

void on_favourite_chip_click(lv_event_t *e)
{
    (void)e;
    if (s_favourites_active) {
        s_favourites_active = false;
        show_previous_rows();
    } else {
        if (s_list_catalog) s_favourite_saved_scroll_y = lv_obj_get_scroll_y(s_list_catalog);
        gui_catalog_fold_keyboard();
        s_favourites_active = true;
        s_favourite_page = 0;
        s_favourite_count = 0;
        s_favourite_fetching = false;
        gui_enqueue_event(ROCK_UI_EVT_FAVOURITES_SHOW, NULL, 0);
        gui_overlay_set(GUI_OVERLAY_LOADING, "Загрузка избранного...", NULL, false);
    }
}

void gui_catalog_search_busy(bool busy)
{
    if (s_search_spinner && s_loupe) {
        if (busy) {
            lv_obj_add_flag(s_loupe, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(s_search_spinner, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_search_spinner, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(s_loupe, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void on_genre_chip_click(lv_event_t *e)
{
    const char *genre = (const char *)lv_event_get_user_data(e);
    if (!genre) return;
    if (!s_search_active && s_list_catalog) {
        s_catalog_saved_scroll_y = lv_obj_get_scroll_y(s_list_catalog);
    }
    s_search_active = true;
    s_favourites_active = false;
    if (s_favourite_chip) lv_obj_set_style_bg_color(s_favourite_chip, ROCK_COLOR_PANEL_2, 0);
    if (s_ta_query) {
        lv_textarea_set_text(s_ta_query, genre);
    }
    gui_catalog_search_busy(true);
    gui_enqueue_event(ROCK_UI_EVT_CATALOG_SEARCH, genre, 0);
}

void gui_catalog_begin_edit(void)
{
    if (s_kb_catalog) lv_obj_remove_flag(s_kb_catalog, LV_OBJ_FLAG_HIDDEN);
    if (s_list_catalog) lv_obj_add_flag(s_list_catalog, LV_OBJ_FLAG_HIDDEN);
}

// Fold the on-screen keyboard without touching the search state: the query
// and its results stay as they are; only the ✕ button and the serial
// SEARCH_CLEAR/CANCEL triggers reset the search deliberately.
void gui_catalog_fold_keyboard(void)
{
    if (s_kb_catalog) lv_obj_add_flag(s_kb_catalog, LV_OBJ_FLAG_HIDDEN);
    if (s_list_catalog) lv_obj_remove_flag(s_list_catalog, LV_OBJ_FLAG_HIDDEN);
}

static void on_query_edit(lv_event_t *e)
{
    (void)e;
    gui_catalog_begin_edit();
}

static void on_catalog_back_click(lv_event_t *e)
{
    (void)e;
    // Back always leaves for the player in one press and never resets the
    // search — returning to the catalog restores it. An open keyboard folds
    // first (query kept); the plain catalog is reached via ✕, not Back.
    if (s_kb_catalog && !lv_obj_has_flag(s_kb_catalog, LV_OBJ_FLAG_HIDDEN)) {
        gui_catalog_fold_keyboard();
        return;
    }
    gui_switch_view(VIEW_NOW_PLAYING);
}

static void on_query_clear_click(lv_event_t *e)
{
    (void)e;
    gui_catalog_exit_search();
}

static void on_kb_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY) {
        const char *txt = lv_textarea_get_text(s_ta_query);
        if (txt && txt[0] != '\0') {
            if (!s_search_active && s_list_catalog) {
                s_catalog_saved_scroll_y = lv_obj_get_scroll_y(s_list_catalog);
            }
            s_search_active = true;
            s_favourites_active = false;
            if (s_favourite_chip) lv_obj_set_style_bg_color(s_favourite_chip, ROCK_COLOR_PANEL_2, 0);
            gui_catalog_search_busy(true);
            gui_enqueue_event(ROCK_UI_EVT_CATALOG_SEARCH, txt, 0);
        } else {
            gui_catalog_exit_search();
        }
    } else if (code == LV_EVENT_CANCEL) {
        // Cancel aborts text editing only: fold the keyboard, keep the
        // query and any executed search (same semantics as Back).
        gui_catalog_fold_keyboard();
    }
}

static void on_search_click(lv_event_t *e)
{
    (void)e;
    if (s_kb_catalog) lv_obj_send_event(s_kb_catalog, LV_EVENT_READY, NULL);
}

static void on_voice_click(lv_event_t *e)
{
    (void)e;
    gui_enqueue_event(ROCK_UI_EVT_VOICE_TOGGLE, NULL, 0);
}

void gui_catalog_voice_state(int state)
{
    if (s_mic) lv_obj_set_style_bg_color(s_mic, state >= 1 && state <= 3 ? ROCK_COLOR_ERROR : ROCK_COLOR_MIC_AMBER, 0);
}


static void on_pill_click(lv_event_t *e)
{
    (void)e;
    if (s_favourites_active) return;
    if (s_load_more_error) {
        ESP_LOGI(TAG, "Pill clicked in error state, retrying cursor='%s'", s_catalog_cursor);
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
    }
}

static lv_obj_t *catalog_build_header(lv_obj_t *parent)
{
    // Header bar: back pill + search field (loupe / text / clear / mic)
    lv_obj_t *header = lv_obj_create(s_view_catalog);
    lv_obj_remove_style_all(header);
    lv_obj_set_size(header, 768, 48);
    lv_obj_set_pos(header, 16, 12);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(header, 16, 0);

    s_btn_back = gui_make_button(header, 110, 44,
                                 ROCK_ICON_ARROW_LEFT " Плеер",
                                 &font_inter_14, on_catalog_back_click, NULL);
    lv_obj_set_style_radius(s_btn_back, ROCK_RADIUS_BUTTON, 0);
    lv_obj_set_style_border_color(s_btn_back, ROCK_COLOR_BORDER, 0);
    lv_obj_set_style_border_width(s_btn_back, 1, 0);

    lv_obj_t *bar = lv_obj_create(header);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, 0, 44);
    lv_obj_set_flex_grow(bar, 1);
    lv_obj_set_style_bg_color(bar, ROCK_COLOR_PANEL, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(bar, ROCK_COLOR_BORDER, 0);
    lv_obj_set_style_border_width(bar, 1, 0);
    lv_obj_set_style_radius(bar, ROCK_RADIUS_WIDGET, 0);
    lv_obj_set_style_pad_left(bar, 14, 0);
    lv_obj_set_style_pad_right(bar, 6, 0);
    lv_obj_set_style_pad_column(bar, 8, 0);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_loupe = lv_label_create(bar);
    lv_label_set_text(s_loupe, ROCK_ICON_SEARCH);
    lv_obj_set_style_text_font(s_loupe, &font_inter_18, 0);
    lv_obj_set_style_text_color(s_loupe, ROCK_COLOR_MUTED, 0);

    s_search_spinner = lv_spinner_create(bar);
    lv_obj_set_size(s_search_spinner, 20, 20);
    lv_obj_set_style_arc_width(s_search_spinner, 3, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_search_spinner, 3, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(s_search_spinner, true, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_search_spinner, ROCK_COLOR_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_search_spinner, ROCK_COLOR_PANEL_2, LV_PART_MAIN);
    lv_obj_add_flag(s_search_spinner, LV_OBJ_FLAG_HIDDEN);

    return bar;
}

static void catalog_build_search_controls(lv_obj_t *bar)
{
    s_ta_query = lv_textarea_create(bar);
    lv_obj_set_height(s_ta_query, 40);
    lv_obj_set_flex_grow(s_ta_query, 1);
    lv_obj_set_style_bg_opa(s_ta_query, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_ta_query, 0, 0);
    lv_obj_set_style_pad_all(s_ta_query, 0, 0);
    lv_obj_set_style_text_color(s_ta_query, ROCK_COLOR_FG, 0);
    lv_obj_set_style_text_font(s_ta_query, &font_inter_18, 0);
    lv_textarea_set_one_line(s_ta_query, true);
    lv_textarea_set_max_length(s_ta_query, 128);
    lv_obj_add_event_cb(s_ta_query, on_query_edit, LV_EVENT_CLICKED, NULL);
    lv_textarea_set_placeholder_text(s_ta_query, "Поиск станций...");

    // Clear (icon ✕, same callback as the former text button)
    lv_obj_t *btn_clear = gui_make_button(bar, 36, 36, ROCK_ICON_CROSS,
                                          &font_inter_18, on_query_clear_click, NULL);
    lv_obj_set_style_bg_opa(btn_clear, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(btn_clear, 0, 0);
    lv_obj_set_style_radius(btn_clear, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(btn_clear, 0), ROCK_COLOR_MUTED, 0);

    lv_obj_t *btn_search = gui_make_button(bar, 70, 36, "Найти",
                                           &font_inter_14, on_search_click, NULL);
    lv_obj_set_style_bg_color(btn_search, ROCK_COLOR_ACCENT, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(btn_search, 0), ROCK_COLOR_WHITE, 0);

    s_mic = gui_make_button(bar, 44, 44, ROCK_ICON_MIC,
                            &font_inter_18, on_voice_click, NULL);
    lv_obj_set_style_radius(s_mic, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_mic, ROCK_COLOR_MIC_AMBER, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(s_mic, 0), ROCK_COLOR_WHITE, 0);

}

static void catalog_build_chips(lv_obj_t *parent)
{
    // Genre chips (48px pills) + right-aligned row counter
    lv_obj_t *cont_chips = lv_obj_create(s_view_catalog);
    lv_obj_remove_style_all(cont_chips);
    lv_obj_set_size(cont_chips, 768, 48);
    lv_obj_set_pos(cont_chips, 16, 68);
    lv_obj_set_flex_flow(cont_chips, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(cont_chips, 8, 0);
    lv_obj_set_scroll_dir(cont_chips, LV_DIR_HOR);

    // shortcut: bundled Inter lacks star glyphs; replace '+'/'*' when fonts are regenerated.
    s_favourite_chip = gui_make_button(cont_chips, LV_SIZE_CONTENT, 48, "* Избранное",
                                       &font_inter_14, on_favourite_chip_click, NULL);
    lv_obj_set_style_radius(s_favourite_chip, 24, 0);
    lv_obj_set_style_border_color(s_favourite_chip, ROCK_COLOR_GOLD_STAR, 0);
    lv_obj_set_style_border_width(s_favourite_chip, 1, 0);

    static const char *genres[] = {"Rock", "Pop", "Jazz", "Metal", "Classical", "News", "Electronic"};
    for (size_t i = 0; i < sizeof(genres) / sizeof(genres[0]); i++) {
        lv_obj_t *chip = gui_make_button(cont_chips, LV_SIZE_CONTENT, 48, genres[i],
                                         &font_inter_14, on_genre_chip_click, (void *)genres[i]);
        lv_obj_set_style_radius(chip, 24, 0);
        lv_obj_set_style_bg_opa(chip, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_color(chip, ROCK_COLOR_BORDER, 0);
        lv_obj_set_style_border_width(chip, 1, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(chip, 0), ROCK_COLOR_MUTED, 0);
        lv_obj_set_style_pad_hor(chip, 18, 0);
    }

    lv_obj_t *sp = lv_obj_create(cont_chips);
    lv_obj_remove_style_all(sp);
    lv_obj_set_flex_grow(sp, 1);

    s_lbl_count = lv_label_create(cont_chips);
    lv_label_set_text(s_lbl_count, "");
    lv_obj_set_style_text_font(s_lbl_count, &font_inter_14, 0);
    lv_obj_set_style_text_color(s_lbl_count, ROCK_COLOR_MUTED, 0);

}

static void catalog_build_list(lv_obj_t *parent)
{
    // Station list (768x236): visible by default, rows hidden until data
    s_list_catalog = lv_obj_create(s_view_catalog);
    lv_obj_remove_style_all(s_list_catalog);
    lv_obj_set_size(s_list_catalog, 768, 236);
    lv_obj_set_pos(s_list_catalog, 16, 124);
    lv_obj_set_flex_flow(s_list_catalog, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_list_catalog, 4, 0);
    lv_obj_set_scrollbar_mode(s_list_catalog, LV_SCROLLBAR_MODE_AUTO);

    if (ensure_catalog_rows()) {
        for (int i = 0; i < ROCK_GUI_MAX_STATIONS; i++) {
            gui_station_row_setup(&s_catalog_rows[i], s_list_catalog, i);
        }
    }

    // Bottom pill container for "Подгрузка..." / "Конец списка"
    s_pill_box = lv_obj_create(s_list_catalog);
    lv_obj_remove_style_all(s_pill_box);
    lv_obj_set_size(s_pill_box, 768, 36);
    lv_obj_set_style_radius(s_pill_box, ROCK_RADIUS_BUTTON, 0);
    lv_obj_set_style_bg_color(s_pill_box, ROCK_COLOR_PANEL, 0);
    lv_obj_set_style_bg_opa(s_pill_box, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(s_pill_box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_pill_box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_lbl_pill = lv_label_create(s_pill_box);
    lv_obj_set_style_text_font(s_lbl_pill, &font_inter_14, 0);
    lv_obj_set_style_text_color(s_lbl_pill, ROCK_COLOR_MUTED, 0);
    lv_label_set_text(s_lbl_pill, "");
    lv_obj_add_flag(s_pill_box, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_pill_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_pill_box, on_pill_click, LV_EVENT_CLICKED, NULL);

    lv_obj_add_event_cb(s_list_catalog, on_catalog_list_scrolled, LV_EVENT_SCROLL, NULL);

}

static void catalog_build_keyboard(lv_obj_t *parent)
{
    // On-screen virtual keyboard (768x236) overlays the list area while
    // editing (gui_catalog_begin_edit swaps the two).
    s_kb_catalog = lv_keyboard_create(s_view_catalog);
    lv_obj_set_size(s_kb_catalog, 768, 236);
    lv_obj_set_align(s_kb_catalog, LV_ALIGN_TOP_LEFT);
    lv_obj_set_pos(s_kb_catalog, 16, 124);
    lv_keyboard_set_textarea(s_kb_catalog, s_ta_query);
    gui_keyboard_install(s_kb_catalog);
    lv_obj_set_style_bg_color(s_kb_catalog, ROCK_COLOR_PANEL, 0);
    lv_obj_set_style_bg_opa(s_kb_catalog, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_kb_catalog, ROCK_COLOR_BORDER_SUBTLE, 0);
    lv_obj_set_style_border_width(s_kb_catalog, 1, 0);
    lv_obj_set_style_radius(s_kb_catalog, ROCK_RADIUS_PANEL, 0);
    lv_obj_set_style_pad_all(s_kb_catalog, 10, 0);
    lv_obj_set_style_pad_row(s_kb_catalog, 6, 0);
    lv_obj_set_style_pad_column(s_kb_catalog, 6, 0);
    // Keys: PANEL_2 r8 + BORDER_SUBTLE ring
    lv_obj_set_style_bg_color(s_kb_catalog, ROCK_COLOR_PANEL_2, LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(s_kb_catalog, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_border_color(s_kb_catalog, ROCK_COLOR_BORDER_SUBTLE, LV_PART_ITEMS);
    lv_obj_set_style_border_width(s_kb_catalog, 1, LV_PART_ITEMS);
    lv_obj_set_style_radius(s_kb_catalog, ROCK_RADIUS_WIDGET, LV_PART_ITEMS);
    lv_obj_set_style_text_color(s_kb_catalog, ROCK_COLOR_FG, LV_PART_ITEMS);
    lv_obj_set_style_text_font(s_kb_catalog, &font_inter_18, LV_PART_ITEMS);
#ifdef LV_BTNMATRIX_CTRL_CUSTOM_1
    // OK key (CHECKED ctrl, see rock_gui_keyboard.c): ACCENT with white glyph
    lv_obj_set_style_bg_color(s_kb_catalog, ROCK_COLOR_ACCENT, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(s_kb_catalog, LV_OPA_COVER, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_border_color(s_kb_catalog, ROCK_COLOR_ACCENT, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_border_width(s_kb_catalog, 0, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(s_kb_catalog, ROCK_COLOR_WHITE, LV_PART_ITEMS | LV_STATE_CHECKED);
#endif
    lv_obj_add_event_cb(s_kb_catalog, on_kb_event, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_kb_catalog, on_kb_event, LV_EVENT_CANCEL, NULL);
    lv_obj_add_flag(s_kb_catalog, LV_OBJ_FLAG_HIDDEN);}

void gui_catalog_build(lv_obj_t *parent)
{
    s_view_catalog = lv_obj_create(parent);
    lv_obj_remove_style_all(s_view_catalog);
    lv_obj_set_size(s_view_catalog, 800, ROCK_CONTENT_HEIGHT);
    lv_obj_set_pos(s_view_catalog, 0, 0);
    lv_obj_add_flag(s_view_catalog, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *bar = catalog_build_header(s_view_catalog);
    catalog_build_search_controls(bar);
    catalog_build_chips(s_view_catalog);
    catalog_build_list(s_view_catalog);
    catalog_build_keyboard(s_view_catalog);
}

void gui_catalog_show(void)
{
    if (s_view_catalog) lv_obj_remove_flag(s_view_catalog, LV_OBJ_FLAG_HIDDEN);
}

void gui_catalog_hide(void)
{
    if (s_view_catalog) lv_obj_add_flag(s_view_catalog, LV_OBJ_FLAG_HIDDEN);
}
