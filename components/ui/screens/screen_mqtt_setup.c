#include "ui/screens/screen_mqtt_setup.h"

#include <string.h>

#include <esp_log.h>

#include "ha_mqtt/ha_mqtt.h"
#include "lvgl.h"
#include "storage/settings.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"

static const char *TAG = "screen_mqtt_setup";

/* Share of the screen the keyboard covers while it is up. */
#define KEYBOARD_PCT 45

static lv_obj_t *form;
static lv_obj_t *ta_uri;
static lv_obj_t *ta_user;
static lv_obj_t *ta_pass;
static lv_obj_t *keyboard;
static lv_obj_t *hint;

/* Set while Save is waiting to hear whether the broker answered. */
static bool waiting;
static uint32_t waiting_since;

#define CONNECT_TIMEOUT_MS 15000

static void keyboard_show(lv_obj_t *ta) {
    lv_keyboard_set_textarea(keyboard, ta);
    lv_obj_remove_flag(keyboard, LV_OBJ_FLAG_HIDDEN);

    /* Give the form only the space above the keyboard, so scrolling the tapped
     * field into view actually puts it somewhere visible. */
    lv_obj_set_height(form, LV_PCT(100 - KEYBOARD_PCT));
    lv_obj_scroll_to_view(ta, LV_ANIM_ON);
}

static void keyboard_hide(void) {
    lv_obj_add_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_height(form, LV_PCT(100));
}

/*
 * LV_EVENT_FOCUSED is not enough on a touch-only device: LVGL only focuses a
 * clicked object when it belongs to an input group (see indev_click_focus),
 * and a pointer indev on its own has none. LV_EVENT_CLICKED always fires, so
 * drive the keyboard from that and keep FOCUSED for encoder or keypad input.
 */
static void ta_event_cb(lv_event_t *e) {
    keyboard_show(lv_event_get_target(e));
}

static void keyboard_event_cb(lv_event_t *e) { keyboard_hide(); }

static void save_cb(lv_event_t *e) {
    const char *uri = lv_textarea_get_text(ta_uri);

    if (strlen(uri) < strlen("mqtt://a")) {
        lv_label_set_text(hint, "Enter a broker URI first");
        return;
    }

    if (!settings_save_mqtt(uri, lv_textarea_get_text(ta_user), lv_textarea_get_text(ta_pass))) {
        lv_label_set_text(hint, "Could not save - URI too long, or storage unavailable");
        return;
    }

    ha_mqtt_config_t cfg;
    ha_mqtt_default_config(&cfg);
    settings_load_mqtt(cfg.uri, cfg.username, cfg.password);

    /* Returns straight away; the client is rebuilt on the publisher task. This
     * used to stop and destroy the client inline, blocking the LVGL task -- and
     * the whole display with it -- until the network timed out. */
    esp_err_t err = ha_mqtt_apply_config(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ha_mqtt_apply_config failed: %s", esp_err_to_name(err));
        lv_label_set_text(hint, "Could not start MQTT client");
        return;
    }

    keyboard_hide();
    waiting_since = lv_tick_get();
    waiting = true;
    lv_label_set_text(hint, "Connecting to the broker...");
}

/*
 * Watch for the outcome instead of claiming success. Saving used to navigate
 * away the moment the client started, which says nothing about whether the
 * address or the credentials were right.
 */
static void on_tick(void) {
    if (!waiting || !hint) return;

    switch (ha_mqtt_get_state()) {
        case HA_MQTT_CONNECTED:
            waiting = false;
            ui_nav_show_panel();
            return;
        case HA_MQTT_FAILED:
            waiting = false;
            lv_label_set_text(hint, "Could not reach the broker. Check the "
                                    "address and credentials.");
            return;
        default:
            break;
    }

    if (lv_tick_elaps(waiting_since) > CONNECT_TIMEOUT_MS) {
        waiting = false;
        lv_label_set_text(hint, "No answer from the broker yet. It will keep "
                                "trying; Cancel to leave this screen.");
    }
}

static void back_cb(lv_event_t *e) { waiting = false; ui_nav_back(); }

static lv_obj_t *field(lv_obj_t *parent, const char *placeholder, bool password) {
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_placeholder_text(ta, placeholder);
    lv_textarea_set_password_mode(ta, password);
    lv_obj_set_width(ta, LV_PCT(100));
    lv_obj_add_event_cb(ta, ta_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(ta, ta_event_cb, LV_EVENT_FOCUSED, NULL);
    return ta;
}

static void create(void *arg) {
    ESP_LOGI(TAG, "Screen Create");

    char uri[SETTINGS_MQTT_URI_LEN] = "";
    char user[SETTINGS_MQTT_USER_LEN] = "";
    char pass[SETTINGS_MQTT_PASS_LEN] = "";
    settings_load_mqtt(uri, user, pass);

    lv_obj_t *scr = lv_scr_act();
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* Scrollable, so every field can be brought above the keyboard. */
    form = lv_obj_create(scr);
    lv_obj_remove_style_all(form);
    lv_obj_set_size(form, LV_PCT(100), LV_PCT(100));
    lv_obj_align(form, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_pad_all(form, 6, 0);
    lv_obj_set_flex_flow(form, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(form, 5, 0);

    lv_obj_t *title = lv_label_create(form);
    lv_label_set_text(title, "Home Assistant broker");
    lv_obj_set_style_text_font(title, UI_FONT_MEDIUM, 0);

    ta_uri = field(form, "mqtt://192.168.1.10:1883", false);
    lv_textarea_set_text(ta_uri, uri[0] ? uri : "mqtt://");

    ta_user = field(form, "username (optional)", false);
    lv_textarea_set_text(ta_user, user);

    ta_pass = field(form, "password (optional)", true);
    lv_textarea_set_text(ta_pass, pass);

    hint = lv_label_create(form);
    lv_obj_set_width(hint, LV_PCT(100));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(hint, UI_COL_MUTED, 0);
    lv_label_set_text(hint, "Tap a field to type. Entities are created "
                            "automatically via MQTT discovery.");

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
    lv_label_set_text(back_label, "Cancel");
    lv_obj_center(back_label);

    lv_obj_t *save = lv_button_create(row);
    lv_obj_set_flex_grow(save, 1);
    lv_obj_set_height(save, LV_PCT(100));
    lv_obj_add_event_cb(save, save_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *save_label = lv_label_create(save);
    lv_label_set_text(save_label, "Save");
    lv_obj_center(save_label);

    /* Created last so it draws over the form, and hidden until a field is
     * tapped -- there is no room for both on a 320px-tall display. */
    keyboard = lv_keyboard_create(scr);
    lv_obj_set_height(keyboard, LV_PCT(KEYBOARD_PCT));
    lv_obj_align(keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(keyboard, keyboard_event_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(keyboard, keyboard_event_cb, LV_EVENT_CANCEL, NULL);
}

static void destroy(void) {
    waiting = false;
    form = NULL;
    ta_uri = NULL;
    ta_user = NULL;
    ta_pass = NULL;
    keyboard = NULL;
    hint = NULL;
}

const ui_screen_t screen_mqtt_setup = {
    .create = create,
    .destroy = destroy,
    .on_tick = on_tick,
};
