#include "ui/screens/screen_wifi_password.h"

#include <string.h>

#include <esp_log.h>

#include "lvgl.h"
#include "storage/settings.h"
#include "wifi/wifi.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"

static lv_obj_t *ta;
static lv_obj_t *status;
static char current_ssid[33];

static const char *TAG = "screen_wifi_password";

static void cancel_cb(lv_event_t *e) { ui_nav_back(); }

static void kb_event(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);

    /* The keyboard's close key raises CANCEL. Ignoring it left the wrong SSID
     * a dead end -- the only way out was to submit a password and wait for the
     * connection to fail. */
    if (code == LV_EVENT_CANCEL) {
        ui_nav_back();
        return;
    }

    if (code == LV_EVENT_READY) {
        const char *pwd = lv_textarea_get_text(ta);
        if (!settings_save_wifi(current_ssid, pwd)) {
            /* Connecting anyway would work until the next reboot and then look
             * like the credentials were never entered. */
            lv_label_set_text(status, "Could not save - storage unavailable");
            return;
        }
        ui_nav_show_wifi_connect();
    }
}

static void create(void *arg) {
    ESP_LOGI(TAG, "Screen Create");

    if (arg) {
        strncpy(current_ssid, arg, sizeof(current_ssid) - 1);
        current_ssid[sizeof(current_ssid) - 1] = '\0';
    } else {
        current_ssid[0] = '\0';
    }

    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, UI_COL_BG, 0);
    lv_obj_set_style_text_color(scr, UI_COL_TEXT, 0);

    lv_obj_t *label = lv_label_create(scr);
    lv_label_set_text_fmt(label, "Password for %s", current_ssid);
    /* A 32-character SSID overran a 240px screen at both ends, so you could
     * not tell which network you were authenticating to. */
    lv_obj_set_width(label, lv_pct(95));
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, 6);


    ta = lv_textarea_create(scr);
    lv_textarea_set_password_mode(ta, true);
    lv_obj_set_width(ta, lv_pct(95));
    lv_obj_align(ta, LV_ALIGN_TOP_MID, 0, 56);


    lv_obj_t *cancel = lv_button_create(scr);
    lv_obj_set_size(cancel, 80, 30);
    lv_obj_set_style_bg_color(cancel, UI_COL_CARD, 0);
    lv_obj_add_event_cb(cancel, cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_align(cancel, LV_ALIGN_TOP_LEFT, 4, 104);
    lv_obj_t *cancel_label = lv_label_create(cancel);
    lv_label_set_text(cancel_label, LV_SYMBOL_LEFT " Back");
    lv_obj_center(cancel_label);

    status = lv_label_create(scr);
    lv_obj_set_width(status, lv_pct(95));
    lv_label_set_long_mode(status, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(status, UI_COL_PENDING, 0);
    lv_obj_set_style_text_align(status, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(status, "");
    lv_obj_align(status, LV_ALIGN_TOP_MID, 0, 140);

    lv_obj_t *kb = lv_keyboard_create(scr);
    lv_keyboard_set_textarea(kb, ta);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_event_cb(kb, kb_event, LV_EVENT_ALL, NULL);
}

static void destroy(void) {
    ta = NULL;
    status = NULL;
    memset(current_ssid, 0, sizeof(current_ssid));
}

const ui_screen_t screen_wifi_password = {
    .create = create,
    .destroy = destroy,
};