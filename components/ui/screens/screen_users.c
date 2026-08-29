/*
 * The panel's user codes: which slots hold one, and what it is.
 *
 * Reading them is one bus message per slot and the panel offers a transmit slot
 * roughly every 400 ms, so forty users is the better part of a minute. The rows
 * are built at once and a reader task fills them in, exactly as the programming
 * list does.
 *
 * The codes are shown in clear. There is nothing to protect them from here --
 * anything on this bus can read every one of them without a credential, which
 * is a property of the panel rather than a choice made here -- and a list of
 * masked codes would be useless for the job this screen exists to do.
 */

#include "ui/screens/screen_users.h"

#include <string.h>

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "lvgl.h"
#include "nx8_panel/nx8_panel.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"

static const char *TAG = "screen_users";

/* The NX-6V2 documents forty; the NX-8 family goes further, but a screen this
 * size is not where somebody manages ninety-nine of them. */
#define USER_SLOTS 40

static lv_obj_t *s_row_label[USER_SLOTS];
static char s_code[USER_SLOTS][8];
static int s_selected = 1;
static volatile uint32_t s_generation;
static volatile bool s_reader_running;

int screen_users_selected(void) { return s_selected; }

static void row_cb(lv_event_t *e) {
    s_selected = (int)(intptr_t)lv_event_get_user_data(e);
    ui_nav_show_user_edit();
}

static void back_cb(lv_event_t *e) { ui_nav_back(); }

static void refresh(void *arg) {
    if ((uint32_t)(uintptr_t)arg != s_generation) return;

    for (int i = 0; i < USER_SLOTS; i++) {
        if (!s_row_label[i]) continue;
        bool empty = s_code[i][0] == '\0' || !strcmp(s_code[i], "-");
        lv_label_set_text(s_row_label[i], empty ? "-" : s_code[i]);
        lv_obj_set_style_text_color(s_row_label[i], empty ? UI_COL_MUTED : UI_COL_TEXT, 0);
    }
}

static void reader_task(void *param) {
    uint32_t gen = (uint32_t)(uintptr_t)param;

    for (int i = 0; i < USER_SLOTS && gen == s_generation; i++) {
        nx8_user_t rec;
        if (nx8_user_read((uint8_t)(i + 1), &rec) != ESP_OK) {
            snprintf(s_code[i], sizeof(s_code[i]), "?");
        } else if (!rec.present) {
            snprintf(s_code[i], sizeof(s_code[i]), "-");
        } else {
            snprintf(s_code[i], sizeof(s_code[i]), "%s", rec.code);
        }
        /* Repaint every few slots rather than every one: forty posts is forty
         * trips through the LVGL lock for a list that is mostly empty. */
        if ((i % 4) == 3) ui_nav_post(refresh, (void *)(uintptr_t)gen);
    }
    ui_nav_post(refresh, (void *)(uintptr_t)gen);

    s_reader_running = false;
    vTaskDelete(NULL);
}

static void create(void *arg) {
    ESP_LOGI(TAG, "Screen Create");

    s_generation++;
    memset(s_row_label, 0, sizeof(s_row_label));
    for (int i = 0; i < USER_SLOTS; i++) snprintf(s_code[i], sizeof(s_code[i]), "..");

    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_pad_all(scr, 6, 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(scr, 6, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "User codes");
    lv_obj_set_style_text_font(title, UI_FONT_MEDIUM, 0);

    lv_obj_t *list = lv_list_create(scr);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_flex_grow(list, 1);
    lv_obj_set_style_bg_color(list, UI_COL_CARD, 0);
    lv_obj_set_style_border_width(list, 0, 0);

    for (int i = 0; i < USER_SLOTS; i++) {
        char label[16];
        snprintf(label, sizeof(label), "User %d", i + 1);

        lv_obj_t *btn = lv_list_add_button(list, NULL, label);
        lv_obj_add_event_cb(btn, row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)(i + 1));

        if (nx8_user_locked((uint8_t)(i + 1))) {
            lv_obj_t *note = lv_label_create(btn);
            lv_label_set_text(note, "master");
            lv_obj_set_style_text_color(note, UI_COL_PENDING, 0);
        }

        s_row_label[i] = lv_label_create(btn);
        lv_label_set_text(s_row_label[i], s_code[i]);
        lv_obj_set_style_text_color(s_row_label[i], UI_COL_MUTED, 0);
    }

    lv_obj_t *back = lv_button_create(scr);
    lv_obj_set_size(back, LV_PCT(100), 36);
    lv_obj_set_style_bg_color(back, UI_COL_CARD, 0);
    lv_obj_add_event_cb(back, back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = lv_label_create(back);
    lv_label_set_text(bl, LV_SYMBOL_LEFT " Back");
    lv_obj_center(bl);

    if (!s_reader_running) {
        s_reader_running = true;
        if (xTaskCreate(reader_task, "user_read", 4096,
                        (void *)(uintptr_t)s_generation, 3, NULL) != pdPASS) {
            s_reader_running = false;
            ESP_LOGE(TAG, "could not start the reader; codes stay blank");
        }
    }
}

static void destroy(void) {
    s_generation++;
    memset(s_row_label, 0, sizeof(s_row_label));
}

const ui_screen_t screen_users = {.create = create, .destroy = destroy};
