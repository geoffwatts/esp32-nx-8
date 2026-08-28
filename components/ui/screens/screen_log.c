#include "ui/screens/screen_log.h"

#include <stdlib.h>

#include <esp_log.h>

#include "diag/diag.h"
#include "lvgl.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"

static const char *TAG = "screen_log";

/* The ring holds more than is worth laying out as one label on a 240px screen,
 * so show the newest slice of it. diag_log_read() keeps the tail when the
 * destination is smaller, which is the half worth reading. */
#define VIEW_BYTES 4096

static lv_obj_t *view;

static void refresh(void) {
    char *text = malloc(VIEW_BYTES);

    if (!text) {
        lv_label_set_text(view, "Out of memory reading the log");
        return;
    }
    size_t n = diag_log_read(text, VIEW_BYTES);
    lv_label_set_text(view, n ? text : "(log is empty)");
    free(text);

    /* Land at the newest output rather than the oldest. */
    lv_obj_scroll_to_y(lv_obj_get_parent(view), LV_COORD_MAX, LV_ANIM_OFF);
}

static void refresh_cb(lv_event_t *e) { refresh(); }

static void clear_cb(lv_event_t *e) {
    diag_log_clear();
    refresh();
}

static void back_cb(lv_event_t *e) { ui_nav_show_diagnostics(); }

static void create(void *arg) {
    ESP_LOGI(TAG, "Screen Create");

    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_pad_all(scr, 4, 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(scr, 4, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text_fmt(title, "Log (%u B, %u lost)",
                          (unsigned)diag_log_size(), (unsigned)diag_log_dropped());

    lv_obj_t *page = lv_obj_create(scr);
    lv_obj_set_width(page, LV_PCT(100));
    lv_obj_set_flex_grow(page, 1);
    lv_obj_set_style_bg_color(page, UI_COL_CARD, 0);
    lv_obj_set_style_border_width(page, 0, 0);
    lv_obj_set_style_pad_all(page, 4, 0);

    view = lv_label_create(page);
    lv_obj_set_width(view, LV_PCT(100));
    lv_label_set_long_mode(view, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(view, UI_COL_TEXT, 0);
    lv_label_set_text(view, "");

    lv_obj_t *row = lv_obj_create(scr);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), 36);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 4, 0);

    struct {
        const char *text;
        lv_event_cb_t cb;
        lv_color_t colour;
    } buttons[] = {
        {LV_SYMBOL_LEFT " Back", back_cb, UI_COL_CARD},
        {LV_SYMBOL_REFRESH, refresh_cb, UI_COL_ARMED},
        {LV_SYMBOL_TRASH, clear_cb, UI_COL_ALARM},
    };

    for (unsigned i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
        lv_obj_t *btn = lv_button_create(row);
        lv_obj_set_flex_grow(btn, i == 0 ? 2 : 1);
        lv_obj_set_height(btn, LV_PCT(100));
        lv_obj_set_style_bg_color(btn, buttons[i].colour, 0);
        lv_obj_add_event_cb(btn, buttons[i].cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *label = lv_label_create(btn);
        lv_label_set_text(label, buttons[i].text);
        lv_obj_center(label);
    }

    refresh();
}

static void destroy(void) { view = NULL; }

const ui_screen_t screen_log = {
    .create = create,
    .destroy = destroy,
};
