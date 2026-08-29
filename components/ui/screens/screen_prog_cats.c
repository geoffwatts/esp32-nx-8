/*
 * Panel programming, top level: the groups the manual itself defines.
 *
 * No code is asked for. The go-to-program code gates the keypad, not the bus --
 * this device reads and writes the panel's configuration without one, as the
 * protocol notes record -- so a prompt here would be theatre. What stands in
 * its place is that this device lives inside the panel box.
 */

#include "ui/screens/screen_prog_cats.h"

#include <esp_log.h>

#include "lvgl.h"
#include "nx8_panel/nx8_prog_table.h"
#include "storage/settings.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"

static const char *TAG = "screen_prog_cats";

/* Which group the next screen should show. Passed this way rather than through
 * the router's string argument: it is an index, and the row that carries it is
 * torn down before the next screen reads it. */
static int s_selected = -1;

int screen_prog_selected_category(void) { return s_selected; }

static void row_cb(lv_event_t *e) {
    s_selected = (int)(intptr_t)lv_event_get_user_data(e);
    ui_nav_show_prog_list();
}

static void back_cb(lv_event_t *e) { ui_nav_back(); }

static void create(void *arg) {
    ESP_LOGI(TAG, "Screen Create");

    nx8_model_t model = (nx8_model_t)settings_load_model();
    lv_obj_t *scr = lv_scr_act();

    lv_obj_set_style_pad_all(scr, 6, 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(scr, 6, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text_fmt(title, "%s programming", nx8_model_name(model));
    lv_obj_set_style_text_font(title, UI_FONT_MEDIUM, 0);

    lv_obj_t *list = lv_list_create(scr);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_flex_grow(list, 1);
    lv_obj_set_style_bg_color(list, UI_COL_CARD, 0);
    lv_obj_set_style_border_width(list, 0, 0);

    int nc = nx8_category_count(model);
    int ns;
    const nx8_setting_t *t = nx8_settings(model, &ns);

    if (!nc) {
        /* A build that left this panel family's tables out is still a working
         * keypad; it just cannot put names to anything. */
        lv_list_add_text(list, "No tables for this panel in this build");
    }

    for (int c = 0; c < nc; c++) {
        int n = 0;
        for (int i = 0; i < ns; i++) {
            if (t[i].category == c) n++;
        }
        if (!n) continue;

        lv_obj_t *btn = lv_list_add_button(list, LV_SYMBOL_SETTINGS,
                                           nx8_category(model, c));
        lv_obj_add_event_cb(btn, row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)c);

        lv_obj_t *count = lv_label_create(btn);
        lv_label_set_text_fmt(count, "%d", n);
        lv_obj_set_style_text_color(count, UI_COL_MUTED, 0);
    }

    lv_obj_t *back = lv_button_create(scr);
    lv_obj_set_size(back, LV_PCT(100), 36);
    lv_obj_set_style_bg_color(back, UI_COL_CARD, 0);
    lv_obj_add_event_cb(back, back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = lv_label_create(back);
    lv_label_set_text(bl, LV_SYMBOL_LEFT " Back");
    lv_obj_center(bl);
}

const ui_screen_t screen_prog_cats = {.create = create};
