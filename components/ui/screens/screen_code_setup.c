#include "ui/screens/screen_code_setup.h"

#include <string.h>

#include <esp_log.h>

#include "lvgl.h"
#include "nx8_panel/nx8_panel.h"
#include "storage/settings.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"

static const char *TAG = "screen_code_setup";

static lv_obj_t *entry_label;
static lv_obj_t *hint_label;
static char entry[SETTINGS_CODE_LEN];

/* A plain numeric pad: the NetworX user code is only ever digits. */
static const char *keymap[] = {
    "1", "2", "3", "\n",
    "4", "5", "6", "\n",
    "7", "8", "9", "\n",
    LV_SYMBOL_BACKSPACE, "0", LV_SYMBOL_OK, "",
};

static void refresh_entry(void) {
    char masked[SETTINGS_CODE_LEN + 1] = "";
    size_t len = strlen(entry);

    for (size_t i = 0; i < len; i++) masked[i] = '*';
    masked[len] = '\0';
    lv_label_set_text(entry_label, len ? masked : "- - - -");
}

static void save_entry(void) {
    size_t len = strlen(entry);

    if (len != 4 && len != 6) {
        lv_label_set_text(hint_label, "Codes are 4 or 6 digits");
        return;
    }

    esp_err_t err = nx8_panel_set_code(entry);
    if (err != ESP_OK) {
        lv_label_set_text(hint_label, "Panel rejected that code");
        return;
    }
    if (!settings_save_code(entry)) {
        /* The panel would accept it for this boot and forget it on reset. */
        lv_label_set_text(hint_label, "Could not save - storage unavailable");
        return;
    }
    ESP_LOGI(TAG, "alarm code stored (%d digits)", (int)len);

    memset(entry, 0, sizeof(entry));
    ui_nav_show_panel();
}

static void key_cb(lv_event_t *e) {
    lv_obj_t *pad = lv_event_get_target(e);
    const char *key = lv_buttonmatrix_get_button_text(pad, lv_buttonmatrix_get_selected_button(pad));
    size_t len = strlen(entry);

    if (!key) return;

    if (!strcmp(key, LV_SYMBOL_BACKSPACE)) {
        if (len) entry[len - 1] = '\0';
    } else if (!strcmp(key, LV_SYMBOL_OK)) {
        save_entry();
        return;
    } else if (len < SETTINGS_CODE_LEN - 1) {
        entry[len] = key[0];
        entry[len + 1] = '\0';
    }
    refresh_entry();
}

/* Closing deletes the box the pressed button lives in, so defer it. */
static void confirm_no_cb(lv_event_t *e) {
    lv_msgbox_close_async(lv_event_get_user_data(e));
}

static void confirm_yes_cb(lv_event_t *e) {
    settings_clear_code();
    nx8_panel_set_code(NULL);
    memset(entry, 0, sizeof(entry));
    refresh_entry();
    lv_label_set_text(hint_label, "Code cleared; remote disarm is off");
    lv_msgbox_close_async(lv_event_get_user_data(e));
}

/* Confirm first: this sits next to Cancel, and one mis-tap silently ends the
 * ability to disarm from the screen or from Home Assistant. */
static void forget_cb(lv_event_t *e) {
    if (!nx8_panel_has_code()) return;

    lv_obj_t *box = lv_msgbox_create(NULL);
    lv_msgbox_add_title(box, "Forget the code?");
    lv_msgbox_add_text(box, "Disarming from this screen and from Home Assistant "
                            "will stop working. Arming is unaffected.");

    lv_obj_t *no = lv_msgbox_add_footer_button(box, "Keep");
    lv_obj_add_event_cb(no, confirm_no_cb, LV_EVENT_CLICKED, box);

    lv_obj_t *yes = lv_msgbox_add_footer_button(box, "Forget");
    lv_obj_set_style_bg_color(yes, UI_COL_ALARM, 0);
    lv_obj_add_event_cb(yes, confirm_yes_cb, LV_EVENT_CLICKED, box);

    lv_obj_center(box);
}

static void back_cb(lv_event_t *e) {
    memset(entry, 0, sizeof(entry));
    ui_nav_back();
}

static void create(void *arg) {
    ESP_LOGI(TAG, "Screen Create");

    memset(entry, 0, sizeof(entry));

    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, UI_COL_BG, 0);
    lv_obj_set_style_text_color(scr, UI_COL_TEXT, 0);
    lv_obj_set_style_pad_all(scr, 6, 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(scr, 5, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "Alarm code");
    lv_obj_set_style_text_font(title, UI_FONT_MEDIUM, 0);

    entry_label = lv_label_create(scr);
    lv_obj_set_width(entry_label, LV_PCT(100));
    lv_obj_set_style_text_align(entry_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(entry_label, UI_FONT_LARGE, 0);
    refresh_entry();

    hint_label = lv_label_create(scr);
    lv_obj_set_width(hint_label, LV_PCT(100));
    lv_label_set_long_mode(hint_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(hint_label, UI_COL_MUTED, 0);
    lv_label_set_text(hint_label, nx8_panel_has_code()
                                      ? "A code is stored. Enter a new one to replace it."
                                      : "Use a dedicated user code, not the master.");

    lv_obj_t *pad = lv_buttonmatrix_create(scr);
    lv_buttonmatrix_set_map(pad, keymap);
    lv_obj_set_width(pad, LV_PCT(100));
    lv_obj_set_flex_grow(pad, 1);
    lv_obj_add_event_cb(pad, key_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *row = lv_obj_create(scr);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), 36);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 6, 0);

    lv_obj_t *back = lv_button_create(row);
    lv_obj_set_flex_grow(back, 1);
    lv_obj_set_height(back, LV_PCT(100));
    lv_obj_set_style_bg_color(back, UI_COL_CARD, 0);
    lv_obj_add_event_cb(back, back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_label = lv_label_create(back);
    lv_label_set_text(back_label, "Cancel");
    lv_obj_center(back_label);

    lv_obj_t *forget = lv_button_create(row);
    lv_obj_set_flex_grow(forget, 1);
    lv_obj_set_height(forget, LV_PCT(100));
    lv_obj_set_style_bg_color(forget, UI_COL_ALARM, 0);
    lv_obj_add_event_cb(forget, forget_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *forget_label = lv_label_create(forget);
    lv_label_set_text(forget_label, "Forget");
    lv_obj_center(forget_label);
}

static void destroy(void) {
    memset(entry, 0, sizeof(entry));
    entry_label = NULL;
    hint_label = NULL;
}

const ui_screen_t screen_code_setup = {
    .create = create,
    .destroy = destroy,
};
