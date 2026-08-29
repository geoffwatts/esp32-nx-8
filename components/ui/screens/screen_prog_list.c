/*
 * Every setting in one programming group, with what the panel currently holds.
 *
 * Values cannot be fetched while building the screen. Each one costs a bus
 * round trip, the panel only offers a transmit slot every ~400 ms, and a group
 * spans up to nineteen locations -- so reading them inline would block the LVGL
 * task for the better part of a minute. The rows appear at once showing "..",
 * and a reader task fills them in a location at a time.
 */

#include "ui/screens/screen_prog_list.h"

#include "ui/screens/screen_prog_cats.h"

#include <string.h>

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "lvgl.h"
#include "nx8_panel/nx8_panel.h"
#include "nx8_panel/nx8_prog_table.h"
#include "storage/settings.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"

static const char *TAG = "screen_prog_list";

/*
 * Bounded on purpose. Zone type characteristics is 271 settings, and a row is
 * a button and two labels; building them all would cost tens of kilobytes to
 * show a list nobody scrolls to the end of on a 320-pixel screen.
 */
#define MAX_ROWS 80

static lv_obj_t *s_value_label[MAX_ROWS];
static const nx8_setting_t *s_item[MAX_ROWS];
static char s_value[MAX_ROWS][12];
static int s_count;
static int s_selected_row = -1;

/*
 * Bumped whenever this screen is built or torn down. The reader task carries
 * the value it started with and stops as soon as they differ, so a task
 * outliving its screen cannot touch freed widgets.
 */
static volatile uint32_t s_generation;
static volatile bool s_reader_running;

const nx8_setting_t *screen_prog_selected_setting(void) {
    if (s_selected_row < 0 || s_selected_row >= s_count) return NULL;
    return s_item[s_selected_row];
}

static void row_cb(lv_event_t *e) {
    s_selected_row = (int)(intptr_t)lv_event_get_user_data(e);
    ui_nav_show_prog_edit();
}

static void back_cb(lv_event_t *e) { ui_nav_back(); }

/** Repaint the value column. Runs on the LVGL task via ui_nav_post(). */
static void refresh_values(void *arg) {
    uint32_t gen = (uint32_t)(uintptr_t)arg;

    if (gen != s_generation) return; /* screen went away while we were reading */
    for (int i = 0; i < s_count; i++) {
        if (s_value_label[i]) lv_label_set_text(s_value_label[i], s_value[i]);
    }
}

/** Read the panel a location at a time, filling in every row it covers. */
static void reader_task(void *param) {
    uint32_t gen = (uint32_t)(uintptr_t)param;
    uint8_t done[32];
    int ndone = 0;

    for (int i = 0; i < s_count && gen == s_generation; i++) {
        uint8_t loc = s_item[i]->location;

        bool seen = false;
        for (int d = 0; d < ndone && !seen; d++) seen = (done[d] == loc);
        if (seen) continue;
        if (ndone < (int)sizeof(done)) done[ndone++] = loc;

        nx8_prog_location_t rec;
        bool ok = nx8_prog_read(0, loc, &rec) == ESP_OK;

        for (int j = 0; j < s_count; j++) {
            if (s_item[j]->location != loc) continue;
            if (!ok || s_item[j]->segment > rec.have) {
                snprintf(s_value[j], sizeof(s_value[j]), "?");
                continue;
            }
            uint8_t cur = rec.data[s_item[j]->segment - 1];
            if (s_item[j]->bit) {
                snprintf(s_value[j], sizeof(s_value[j]), "%s",
                         (cur & (1 << (s_item[j]->bit - 1))) ? "On" : "Off");
            } else {
                snprintf(s_value[j], sizeof(s_value[j]), "%u", cur);
            }
        }
        ui_nav_post(refresh_values, (void *)(uintptr_t)gen);
    }

    s_reader_running = false;
    vTaskDelete(NULL);
}

static void create(void *arg) {
    nx8_model_t model = (nx8_model_t)settings_load_model();
    int category = screen_prog_selected_category();
    int ns;
    const nx8_setting_t *t = nx8_settings(model, &ns);

    s_generation++;
    s_count = 0;
    s_selected_row = -1;
    memset(s_value_label, 0, sizeof(s_value_label));

    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_pad_all(scr, 6, 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(scr, 6, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    const char *cname = nx8_category(model, category);
    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, cname ? cname : "Programming");
    lv_obj_set_style_text_font(title, UI_FONT_MEDIUM, 0);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_obj_set_width(title, LV_PCT(100));

    lv_obj_t *list = lv_list_create(scr);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_flex_grow(list, 1);
    lv_obj_set_style_bg_color(list, UI_COL_CARD, 0);
    lv_obj_set_style_border_width(list, 0, 0);

    int total = 0;
    for (int i = 0; i < ns; i++) {
        if (t[i].category != category) continue;
        total++;
        if (s_count >= MAX_ROWS) continue;

        int row = s_count;
        s_item[row] = &t[i];
        snprintf(s_value[row], sizeof(s_value[row]), "..");

        lv_obj_t *btn = lv_list_add_button(list, NULL, t[i].text);
        lv_obj_add_event_cb(btn, row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)row);

        s_value_label[row] = lv_label_create(btn);
        lv_label_set_text(s_value_label[row], s_value[row]);
        lv_obj_set_style_text_color(s_value_label[row], UI_COL_MUTED, 0);
        s_count++;
    }

    if (total > s_count) {
        lv_list_add_text(list, "More settings here than fit; use the console");
        ESP_LOGW(TAG, "category %d has %d settings, showing %d", category, total, s_count);
    }
    if (!s_count) lv_list_add_text(list, "Nothing in this group");

    lv_obj_t *back = lv_button_create(scr);
    lv_obj_set_size(back, LV_PCT(100), 36);
    lv_obj_set_style_bg_color(back, UI_COL_CARD, 0);
    lv_obj_add_event_cb(back, back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = lv_label_create(back);
    lv_label_set_text(bl, LV_SYMBOL_LEFT " Back");
    lv_obj_center(bl);

    if (s_count && !s_reader_running) {
        s_reader_running = true;
        if (xTaskCreate(reader_task, "prog_read", 4096,
                        (void *)(uintptr_t)s_generation, 3, NULL) != pdPASS) {
            s_reader_running = false;
            ESP_LOGE(TAG, "could not start the reader; values stay blank");
        }
    }
}

static void destroy(void) {
    /* Invalidate whatever the reader is holding before the widgets go. */
    s_generation++;
    s_count = 0;
    memset(s_value_label, 0, sizeof(s_value_label));
}

const ui_screen_t screen_prog_list = {.create = create, .destroy = destroy};
