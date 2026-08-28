#include "ui/screens/screen_events.h"

#include <stdio.h>

#include <esp_log.h>

#include "evlog/evlog.h"
#include "lvgl.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"

static const char *TAG = "screen_events";

/* Enough history to explain a night, few enough to lay out on a 240px screen. */
#define SHOW_EVENTS 40

static lv_obj_t *view;

static void refresh(void) {
    evlog_record_t *records = malloc(sizeof(evlog_record_t) * SHOW_EVENTS);

    if (!records) {
        lv_label_set_text(view, "Out of memory reading events");
        return;
    }

    int count = evlog_read(records, SHOW_EVENTS);
    if (count == 0) {
        lv_label_set_text(view, "(no events recorded)");
        free(records);
        return;
    }

    /* One string rather than a widget per row: 40 labels would cost far more
     * than the few KB of text they hold. */
    size_t cap = (size_t)count * (EVLOG_TEXT_MAX + 32) + 1;
    char *text = malloc(cap);
    if (!text) {
        lv_label_set_text(view, "Out of memory formatting events");
        free(records);
        return;
    }

    size_t used = 0;
    for (int i = 0; i < count && used < cap - 1; i++) {
        uint32_t h = records[i].uptime_s / 3600;
        uint32_t m = (records[i].uptime_s / 60) % 60;
        uint32_t sec = records[i].uptime_s % 60;
        int n = snprintf(text + used, cap - used, "%lu:%02lu:%02lu %-6s %s\n",
                         (unsigned long)h, (unsigned long)m, (unsigned long)sec,
                         evlog_type_name((evlog_type_t)records[i].type), records[i].text);
        if (n <= 0) break;
        used += (size_t)n < cap - used ? (size_t)n : cap - used - 1;
    }

    lv_label_set_text(view, text);
    free(text);
    free(records);

    lv_obj_scroll_to_y(lv_obj_get_parent(view), LV_COORD_MAX, LV_ANIM_OFF);
}

static void refresh_cb(lv_event_t *e) { refresh(); }

static void clear_cb(lv_event_t *e) {
    evlog_clear();
    refresh();
}

static void back_cb(lv_event_t *e) { ui_nav_back(); }

static void create(void *arg) {
    ESP_LOGI(TAG, "Screen Create");

    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_pad_all(scr, 4, 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(scr, 4, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "Events (survives reboots)");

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
        int grow;
    } buttons[] = {
        {LV_SYMBOL_LEFT " Back", back_cb, UI_COL_CARD, 2},
        {LV_SYMBOL_REFRESH, refresh_cb, UI_COL_ARMED, 1},
        {LV_SYMBOL_TRASH, clear_cb, UI_COL_ALARM, 1},
    };

    for (unsigned i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
        lv_obj_t *btn = lv_button_create(row);
        lv_obj_set_flex_grow(btn, buttons[i].grow);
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

const ui_screen_t screen_events = {
    .create = create,
    .destroy = destroy,
};
