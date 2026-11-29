/*
 * Change one programming setting.
 *
 * Writing is deliberately slower than reading: a bus round trip to fetch the
 * location, a write, and another read to confirm it took. The panel gives no
 * other signal -- a write it ignored looks exactly like one it accepted -- so
 * the screen waits for that confirmation before saying anything happened.
 */

#include "ui/screens/screen_prog_edit.h"

#include "ui/screens/screen_prog_list.h"

#include <stdlib.h>
#include <string.h>

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "lvgl.h"
#include "nx8_panel/nx8_logic.h"
#include "nx8_panel/nx8_panel.h"
#include "nx8_panel/nx8_prog_table.h"
#include "storage/settings.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"

static const char *TAG = "screen_prog_edit";

static const nx8_setting_t *s_set;
static lv_obj_t *s_status;
static lv_obj_t *s_switch;
static lv_obj_t *s_value;
static lv_obj_t *s_save;
static int s_number;
static volatile uint32_t s_generation;

/* What the writer task is trying to store, and how it went. */
static uint8_t s_want;
static volatile int s_result;

static void back_cb(lv_event_t *e) { ui_nav_back(); }

static void show_result(void *arg) {
    if ((uint32_t)(uintptr_t)arg != s_generation || !s_status) return;

    if (s_result == ESP_OK) {
        lv_label_set_text(s_status, LV_SYMBOL_OK " Saved and verified");
        lv_obj_set_style_text_color(s_status, UI_COL_DISARMED, 0);
    } else if (s_result == ESP_ERR_NOT_ALLOWED) {
        lv_label_set_text(s_status, "Refused: this location holds the\nprogram code");
        lv_obj_set_style_text_color(s_status, UI_COL_ALARM, 0);
    } else {
        lv_label_set_text(s_status, LV_SYMBOL_CLOSE " Not saved; the panel did not\nconfirm it");
        lv_obj_set_style_text_color(s_status, UI_COL_ALARM, 0);
    }
    if (s_save) lv_obj_clear_state(s_save, LV_STATE_DISABLED);
}

static void writer_task(void *param) {
    uint32_t gen = (uint32_t)(uintptr_t)param;

    ESP_LOGW(TAG, "writing location %u segment %u = %u (%s)", s_set->location,
             s_set->segment, s_want, s_set->text);
    s_result = nx8_prog_set(0, s_set->location, s_set->segment - 1, s_want);
    ESP_LOGW(TAG, "location %u segment %u: %s", s_set->location, s_set->segment,
             s_result == ESP_OK ? "saved and verified" : esp_err_to_name(s_result));
    if (gen == s_generation) ui_nav_post(show_result, (void *)(uintptr_t)gen);
    vTaskDelete(NULL);
}

static void save_cb(lv_event_t *e) {
    if (!s_set) return;

    if (s_set->bit) {
        /* Read-modify-write happens inside nx8_prog_set(); here we only need
         * the bit's new state, which the switch holds. */
        nx8_prog_location_t rec;
        if (nx8_prog_read(0, s_set->location, &rec) != ESP_OK) {
            lv_label_set_text(s_status, "Could not read the panel");
            return;
        }
        uint8_t cur = rec.data[s_set->segment - 1];
        bool on = lv_obj_has_state(s_switch, LV_STATE_CHECKED);
        s_want = on ? (uint8_t)(cur | (1 << (s_set->bit - 1)))
                    : (uint8_t)(cur & ~(1 << (s_set->bit - 1)));
    } else {
        s_want = (uint8_t)s_number;
    }

    lv_obj_add_state(s_save, LV_STATE_DISABLED);
    lv_label_set_text(s_status, "Writing, then reading it back...");
    lv_obj_set_style_text_color(s_status, UI_COL_MUTED, 0);

    if (xTaskCreate(writer_task, "prog_write", 4096,
                    (void *)(uintptr_t)s_generation, 3, NULL) != pdPASS) {
        lv_label_set_text(s_status, "Could not start the write");
        lv_obj_clear_state(s_save, LV_STATE_DISABLED);
    }
}

static void bump(int delta) {
    int v = s_number + delta;
    if (v < s_set->min) v = s_set->min;
    if (v > s_set->max) v = s_set->max;
    s_number = v;
    lv_label_set_text_fmt(s_value, "%d", s_number);
}

static void minus_cb(lv_event_t *e) { bump(-(int)(intptr_t)lv_event_get_user_data(e)); }
static void plus_cb(lv_event_t *e) { bump((int)(intptr_t)lv_event_get_user_data(e)); }

static lv_obj_t *step_button(lv_obj_t *parent, const char *text, int step, bool up) {
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 52, 44);
    lv_obj_set_style_bg_color(b, UI_COL_CARD, 0);
    lv_obj_add_event_cb(b, up ? plus_cb : minus_cb, LV_EVENT_CLICKED,
                        (void *)(intptr_t)step);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    return b;
}

static void create(void *arg) {
    s_set = screen_prog_selected_setting();
    s_generation++;
    s_switch = s_value = s_save = s_status = NULL;

    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_pad_all(scr, 8, 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(scr, 8, 0);
    lv_obj_set_flex_align(scr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    if (!s_set) {
        lv_obj_t *l = lv_label_create(scr);
        lv_label_set_text(l, "Nothing selected");
        return;
    }

    lv_obj_t *name = lv_label_create(scr);
    lv_label_set_text(name, s_set->text);
    lv_label_set_long_mode(name, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(name, LV_PCT(100));
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *where = lv_label_create(scr);
    lv_label_set_text_fmt(where, "location %u, segment %u", s_set->location,
                          s_set->segment);
    lv_obj_set_style_text_color(where, UI_COL_MUTED, 0);

    /* Read the present value before offering to change it. One round trip, and
     * the screen is not usable without it. */
    nx8_prog_location_t rec;
    bool have = nx8_prog_read(0, s_set->location, &rec) == ESP_OK &&
                s_set->segment <= rec.have;
    uint8_t cur = have ? rec.data[s_set->segment - 1] : 0;

    if (s_set->bit) {
        s_switch = lv_switch_create(scr);
        lv_obj_set_size(s_switch, 72, 38);
        if (have && (cur & (1 << (s_set->bit - 1)))) {
            lv_obj_add_state(s_switch, LV_STATE_CHECKED);
        }
    } else {
        s_number = have ? cur : s_set->min;

        s_value = lv_label_create(scr);
        lv_label_set_text_fmt(s_value, "%d", s_number);
        lv_obj_set_style_text_font(s_value, UI_FONT_LARGE, 0);

        lv_obj_t *range = lv_label_create(scr);
        lv_label_set_text_fmt(range, "%u to %u", s_set->min, s_set->max);
        lv_obj_set_style_text_color(range, UI_COL_MUTED, 0);

        lv_obj_t *row = lv_obj_create(scr);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_PCT(100), 48);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 6, 0);
        /* Tens as well as ones: these run to 255, and a range like 30-255 is a
         * long way to travel one tap at a time. */
        step_button(row, "-10", 10, false);
        step_button(row, "-", 1, false);
        step_button(row, "+", 1, true);
        step_button(row, "+10", 10, true);
    }

    s_status = lv_label_create(scr);
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_status, LV_PCT(100));
    lv_obj_set_style_text_align(s_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(s_status, UI_COL_MUTED, 0);

    nx8_model_t model = (nx8_model_t)settings_load_model();
    bool installer_code_location = nx8_prog_location_locked(model, s_set->location);
    if (!have) {
        lv_label_set_text(s_status, "Could not read the current value");
    } else if (installer_code_location) {
        lv_label_set_text(s_status,
                          "This location holds the program code.\nIt is read-only here.");
    } else {
        lv_label_set_text(s_status, "");
    }

    s_save = lv_button_create(scr);
    lv_obj_set_size(s_save, LV_PCT(100), 40);
    lv_obj_add_event_cb(s_save, save_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *sl = lv_label_create(s_save);
    lv_label_set_text(sl, "Save");
    lv_obj_center(sl);
    if (!have || installer_code_location) {
        lv_obj_add_state(s_save, LV_STATE_DISABLED);
    }

    lv_obj_t *back = lv_button_create(scr);
    lv_obj_set_size(back, LV_PCT(100), 36);
    lv_obj_set_style_bg_color(back, UI_COL_CARD, 0);
    lv_obj_add_event_cb(back, back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = lv_label_create(back);
    lv_label_set_text(bl, LV_SYMBOL_LEFT " Back");
    lv_obj_center(bl);
}

static void destroy(void) {
    s_generation++;
    s_status = s_switch = s_value = s_save = NULL;
}

const ui_screen_t screen_prog_edit = {.create = create, .destroy = destroy};
