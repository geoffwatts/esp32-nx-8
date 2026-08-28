#include "ui/screens/screen_console_setup.h"

#include <string.h>

#include <esp_log.h>

#include "lvgl.h"
#include "netcli/netcli.h"
#include "storage/settings.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"
#include "wifi/wifi.h"

static const char *TAG = "screen_console_setup";

#define KEYBOARD_PCT 45

/* Short enough to be typeable on a 240px keyboard, long enough to be worth
 * having. The console is plaintext on the LAN, so this is a barrier against
 * casual access and mistakes, not against a determined attacker. */
#define PASS_MIN 6

static lv_obj_t *form;
static lv_obj_t *ta_pass;
static lv_obj_t *keyboard;
static lv_obj_t *hint;

static void keyboard_show(lv_obj_t *ta) {
    lv_keyboard_set_textarea(keyboard, ta);
    lv_obj_remove_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_height(form, LV_PCT(100 - KEYBOARD_PCT));
    lv_obj_scroll_to_view(ta, LV_ANIM_ON);
}

static void keyboard_hide(void) {
    lv_obj_add_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_height(form, LV_PCT(100));
}

static void ta_event_cb(lv_event_t *e) { keyboard_show(lv_event_get_target(e)); }
static void keyboard_event_cb(lv_event_t *e) { keyboard_hide(); }
static void back_cb(lv_event_t *e) { ui_nav_back(); }

static void save_cb(lv_event_t *e) {
    const char *pass = lv_textarea_get_text(ta_pass);

    if (strlen(pass) < PASS_MIN) {
        lv_label_set_text_fmt(hint, "At least %d characters", PASS_MIN);
        return;
    }
    if (!settings_save_console_pass(pass)) {
        lv_label_set_text(hint, "Could not save - storage unavailable");
        return;
    }
    ESP_LOGI(TAG, "console password set");
    lv_textarea_set_text(ta_pass, "");
    keyboard_hide();
    lv_label_set_text(hint, "Saved. Configuration commands are now unlocked "
                            "with 'login <password>'.");
}

static void clear_cb(lv_event_t *e) {
    settings_clear_console_pass();
    lv_textarea_set_text(ta_pass, "");
    lv_label_set_text(hint, "Cleared. The console is read-only again.");
}

static void create(void *arg) {
    ESP_LOGI(TAG, "Screen Create");

    char ip[16];

    lv_obj_t *scr = lv_scr_act();
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    form = lv_obj_create(scr);
    lv_obj_remove_style_all(form);
    lv_obj_set_size(form, LV_PCT(100), LV_PCT(100));
    lv_obj_align(form, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_pad_all(form, 6, 0);
    lv_obj_set_flex_flow(form, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(form, 6, 0);

    lv_obj_t *title = lv_label_create(form);
    lv_label_set_text(title, "Remote console");
    lv_obj_set_style_text_font(title, UI_FONT_MEDIUM, 0);

    lv_obj_t *where = lv_label_create(form);
    lv_obj_set_width(where, LV_PCT(100));
    lv_label_set_long_mode(where, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(where, UI_COL_MUTED, 0);
    if (netcli_port() && wifi_get_ip(ip, sizeof(ip))) {
        lv_label_set_text_fmt(where, "nc %s %u", ip, netcli_port());
    } else {
        lv_label_set_text(where, "Starts once the network is up.");
    }

    ta_pass = lv_textarea_create(form);
    lv_textarea_set_one_line(ta_pass, true);
    lv_textarea_set_password_mode(ta_pass, true);
    lv_textarea_set_placeholder_text(ta_pass, "console password");
    lv_obj_set_width(ta_pass, LV_PCT(100));
    lv_obj_add_event_cb(ta_pass, ta_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(ta_pass, ta_event_cb, LV_EVENT_FOCUSED, NULL);

    hint = lv_label_create(form);
    lv_obj_set_width(hint, LV_PCT(100));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(hint, UI_COL_MUTED, 0);
    lv_label_set_text(hint, settings_have_console_pass()
                                ? "A password is set. Diagnostics are readable without it; "
                                  "changing settings needs it. Arming is never available there."
                                : "Without a password the console is read-only. It can never "
                                  "arm, disarm, or reveal the alarm code.");

    lv_obj_t *row = lv_obj_create(form);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), 40);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 6, 0);

    lv_obj_t *back = lv_button_create(row);
    lv_obj_set_flex_grow(back, 1);
    lv_obj_set_height(back, LV_PCT(100));
    lv_obj_set_style_bg_color(back, UI_COL_CARD, 0);
    lv_obj_add_event_cb(back, back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_label = lv_label_create(back);
    lv_label_set_text(back_label, LV_SYMBOL_LEFT " Back");
    lv_obj_center(back_label);

    lv_obj_t *clear = lv_button_create(row);
    lv_obj_set_flex_grow(clear, 1);
    lv_obj_set_height(clear, LV_PCT(100));
    lv_obj_set_style_bg_color(clear, UI_COL_ALARM, 0);
    lv_obj_add_event_cb(clear, clear_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *clear_label = lv_label_create(clear);
    lv_label_set_text(clear_label, "Clear");
    lv_obj_center(clear_label);

    lv_obj_t *save = lv_button_create(row);
    lv_obj_set_flex_grow(save, 1);
    lv_obj_set_height(save, LV_PCT(100));
    lv_obj_add_event_cb(save, save_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *save_label = lv_label_create(save);
    lv_label_set_text(save_label, "Save");
    lv_obj_center(save_label);

    keyboard = lv_keyboard_create(scr);
    lv_obj_set_height(keyboard, LV_PCT(KEYBOARD_PCT));
    lv_obj_align(keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(keyboard, keyboard_event_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(keyboard, keyboard_event_cb, LV_EVENT_CANCEL, NULL);
}

static void destroy(void) {
    form = NULL;
    ta_pass = NULL;
    keyboard = NULL;
    hint = NULL;
}

const ui_screen_t screen_console_setup = {
    .create = create,
    .destroy = destroy,
};
