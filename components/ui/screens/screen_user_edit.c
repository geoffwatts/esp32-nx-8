/*
 * Set or clear one user's code.
 *
 * Both are the same message to the panel -- deleting is a write with 0xff in
 * place of the digits, which is what the keypad's "four stars instead of a
 * code" produces -- so Save and Delete differ only in what they hand over.
 */

#include "ui/screens/screen_user_edit.h"

#include <string.h>

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "lvgl.h"
#include "nx8_panel/nx8_panel.h"
#include "ui/screens/screen_users.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"

static const char *TAG = "screen_user_edit";

static int s_user;
static lv_obj_t *s_entry;
static lv_obj_t *s_status;
static lv_obj_t *s_save;
static lv_obj_t *s_delete;
static char s_pending[8];
static volatile uint32_t s_generation;
static volatile int s_result;
static volatile bool s_deleting;

static void back_cb(lv_event_t *e) { ui_nav_back(); }

static void busy(bool on) {
    if (s_save) {
        if (on) lv_obj_add_state(s_save, LV_STATE_DISABLED);
        else lv_obj_clear_state(s_save, LV_STATE_DISABLED);
    }
    if (s_delete) {
        if (on) lv_obj_add_state(s_delete, LV_STATE_DISABLED);
        else lv_obj_clear_state(s_delete, LV_STATE_DISABLED);
    }
}

static void show_result(void *arg) {
    if ((uint32_t)(uintptr_t)arg != s_generation || !s_status) return;

    if (s_result == ESP_OK) {
        lv_label_set_text_fmt(s_status, LV_SYMBOL_OK " User %d %s", s_user,
                              s_deleting ? "deleted" : "saved");
        lv_obj_set_style_text_color(s_status, UI_COL_DISARMED, 0);
        if (s_entry && !s_deleting) lv_textarea_set_text(s_entry, "");
    } else if (s_result == ESP_ERR_NOT_ALLOWED) {
        lv_label_set_text(s_status, "Refused: user 1 is the master code");
        lv_obj_set_style_text_color(s_status, UI_COL_ALARM, 0);
    } else if (s_result == ESP_ERR_INVALID_ARG) {
        lv_label_set_text(s_status, "A code is four or six digits");
        lv_obj_set_style_text_color(s_status, UI_COL_ALARM, 0);
    } else {
        lv_label_set_text(s_status, LV_SYMBOL_CLOSE " The panel did not confirm it");
        lv_obj_set_style_text_color(s_status, UI_COL_ALARM, 0);
    }
    busy(false);
}

static void writer_task(void *param) {
    uint32_t gen = (uint32_t)(uintptr_t)param;

    ESP_LOGW(TAG, "user %d: %s", s_user, s_deleting ? "delete" : "set");
    s_result = nx8_user_write((uint8_t)s_user, s_deleting ? NULL : s_pending);
    ESP_LOGW(TAG, "user %d: %s", s_user,
             s_result == ESP_OK ? "done" : esp_err_to_name(s_result));

    if (gen == s_generation) ui_nav_post(show_result, (void *)(uintptr_t)gen);
    vTaskDelete(NULL);
}

static void start_write(bool deleting) {
    s_deleting = deleting;
    if (!deleting) {
        const char *txt = s_entry ? lv_textarea_get_text(s_entry) : "";
        size_t n = strlen(txt);
        if (n != 4 && n != 6) {
            lv_label_set_text(s_status, "A code is four or six digits");
            lv_obj_set_style_text_color(s_status, UI_COL_ALARM, 0);
            return;
        }
        snprintf(s_pending, sizeof(s_pending), "%s", txt);
    }

    busy(true);
    lv_label_set_text(s_status, "Writing, then reading it back...");
    lv_obj_set_style_text_color(s_status, UI_COL_MUTED, 0);

    if (xTaskCreate(writer_task, "user_write", 4096,
                    (void *)(uintptr_t)s_generation, 3, NULL) != pdPASS) {
        lv_label_set_text(s_status, "Could not start the write");
        busy(false);
    }
}

static void save_cb(lv_event_t *e) { start_write(false); }
static void delete_cb(lv_event_t *e) { start_write(true); }

static void create(void *arg) {
    s_user = screen_users_selected();
    s_generation++;
    s_entry = s_status = s_save = s_delete = NULL;

    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_pad_all(scr, 6, 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(scr, 4, 0);
    lv_obj_set_flex_align(scr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text_fmt(title, "User %d", s_user);
    lv_obj_set_style_text_font(title, UI_FONT_MEDIUM, 0);

    bool locked = nx8_user_locked((uint8_t)s_user);

    s_entry = lv_textarea_create(scr);
    lv_obj_set_width(s_entry, LV_PCT(100));
    lv_textarea_set_one_line(s_entry, true);
    lv_textarea_set_max_length(s_entry, 6);
    lv_textarea_set_accepted_chars(s_entry, "0123456789");
    lv_textarea_set_placeholder_text(s_entry, "new code");
    lv_obj_set_style_text_align(s_entry, LV_TEXT_ALIGN_CENTER, 0);

    s_status = lv_label_create(scr);
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_status, LV_PCT(100));
    lv_obj_set_style_text_align(s_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(s_status, UI_COL_MUTED, 0);
    lv_label_set_text(s_status, locked ? "User 1 is the master code and is\n"
                                         "changed at the keypad, not here."
                                       : "");

    lv_obj_t *row = lv_obj_create(scr);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), 40);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 6, 0);

    s_save = lv_button_create(row);
    lv_obj_set_flex_grow(s_save, 1);
    lv_obj_set_height(s_save, 40);
    lv_obj_add_event_cb(s_save, save_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *sl = lv_label_create(s_save);
    lv_label_set_text(sl, "Save");
    lv_obj_center(sl);

    s_delete = lv_button_create(row);
    lv_obj_set_flex_grow(s_delete, 1);
    lv_obj_set_height(s_delete, 40);
    lv_obj_set_style_bg_color(s_delete, UI_COL_ALARM, 0);
    lv_obj_add_event_cb(s_delete, delete_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *dl = lv_label_create(s_delete);
    lv_label_set_text(dl, "Delete");
    lv_obj_center(dl);

    if (locked) busy(true);

    lv_obj_t *back = lv_button_create(scr);
    lv_obj_set_size(back, LV_PCT(100), 34);
    lv_obj_set_style_bg_color(back, UI_COL_CARD, 0);
    lv_obj_add_event_cb(back, back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = lv_label_create(back);
    lv_label_set_text(bl, LV_SYMBOL_LEFT " Back");
    lv_obj_center(bl);

    /* Number pad last so it sits at the bottom, and attached to the entry so
     * the digits go somewhere. */
    lv_obj_t *kb = lv_keyboard_create(scr);
    lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_NUMBER);
    lv_obj_set_width(kb, LV_PCT(100));
    lv_obj_set_flex_grow(kb, 1);
    lv_keyboard_set_textarea(kb, s_entry);
    if (locked) lv_obj_add_state(kb, LV_STATE_DISABLED);
}

static void destroy(void) {
    s_generation++;
    s_entry = s_status = s_save = s_delete = NULL;
    memset(s_pending, 0, sizeof(s_pending));
}

const ui_screen_t screen_user_edit = {.create = create, .destroy = destroy};
