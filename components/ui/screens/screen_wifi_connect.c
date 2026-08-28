#include "ui/screens/screen_wifi_connect.h"

#include <esp_log.h>

#include "lvgl.h"
#include "storage/settings.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"
#include "wifi/wifi.h"

static const char *TAG = "screen_wifi_connect";

/* Beyond this the attempt has clearly not worked. The driver keeps retrying in
 * the background regardless; this is only about not stranding the user on a
 * spinner with no way off it. */
#define CONNECT_TIMEOUT_MS 30000

static lv_obj_t *status_label;
static uint32_t started_at;
static bool done;

static void connect_done_on_lvgl(void *arg) {
    esp_err_t status = (esp_err_t)(intptr_t)arg;

    if (done) return;
    done = true;

    if (status != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi connect failed: %s", esp_err_to_name(status));
        ui_nav_restart_wifi_setup();
        return;
    }

    /* The broker is started by the link callback in main, which also covers a
     * first attempt that failed and a later retry that succeeded. */
    if (!settings_have_mqtt()) {
        ui_nav_show_mqtt_setup();
        return;
    }
    ui_nav_show_panel();
}

/* Runs on the Wi-Fi task, whose stack is nowhere near big enough to build a
 * screen -- hand the work to the LVGL task. */
static void on_connect_done(esp_err_t status) {
    ui_nav_post(connect_done_on_lvgl, (void *)(intptr_t)status);
}

static void cancel_cb(lv_event_t *e) {
    done = true;
    ui_nav_restart_wifi_setup();
}

/* A wrong password produced a spinner and nothing else, which looks identical
 * to a hung device. */
static void on_tick(void) {
    if (done || !status_label) return;

    uint32_t elapsed = lv_tick_elaps(started_at);
    if (elapsed < CONNECT_TIMEOUT_MS) {
        lv_label_set_text_fmt(status_label, "%u s", (unsigned)(elapsed / 1000));
        return;
    }

    done = true;
    lv_label_set_text(status_label, "Still trying in the background.\n"
                                    "Check the password, or pick another network.");
}

static void create(void *arg) {
    ESP_LOGI(TAG, "Screen Create");

    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, UI_COL_BG, 0);
    lv_obj_set_style_text_color(scr, UI_COL_TEXT, 0);

    char ssid[SETTINGS_SSID_LEN] = "";
    char pass[SETTINGS_PASS_LEN] = "";
    settings_load_wifi(ssid, pass);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text_fmt(title, "Joining %s", ssid);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -50);

    lv_obj_t *spinner = lv_spinner_create(scr);
    lv_obj_set_size(spinner, 50, 50);
    lv_obj_align(spinner, LV_ALIGN_CENTER, 0, -10);

    status_label = lv_label_create(scr);
    lv_obj_set_width(status_label, lv_pct(90));
    lv_label_set_long_mode(status_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(status_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(status_label, UI_COL_MUTED, 0);
    lv_label_set_text(status_label, "0 s");
    lv_obj_align(status_label, LV_ALIGN_CENTER, 0, 50);

    lv_obj_t *cancel = lv_button_create(scr);
    lv_obj_set_size(cancel, lv_pct(60), 38);
    lv_obj_set_style_bg_color(cancel, UI_COL_CARD, 0);
    lv_obj_add_event_cb(cancel, cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_align(cancel, LV_ALIGN_BOTTOM_MID, 0, -12);
    lv_obj_t *cancel_label = lv_label_create(cancel);
    lv_label_set_text(cancel_label, "Choose another network");
    lv_obj_center(cancel_label);

    done = false;
    started_at = lv_tick_get();
    wifi_connect(on_connect_done);
}

static void destroy(void) {
    status_label = NULL;
    done = true;
}

const ui_screen_t screen_wifi_connect = {
    .create = create,
    .destroy = destroy,
    .on_tick = on_tick,
    .transient = true,
};
