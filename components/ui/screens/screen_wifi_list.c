#include "ui/screens/screen_wifi_list.h"

#include <esp_log.h>

#include "lvgl.h"
#include "storage/settings.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"
#include "wifi/wifi.h"

#define MAX_NETWORKS 20

static const char *TAG = "screen_wifi_list";

static lv_obj_t *list;
static lv_obj_t *spinner;

/* Held across the async scan callback, and indexed by the row handlers. */
static wifi_ap_t s_aps[MAX_NETWORKS];
static int s_ap_count;

/*
 * Rows carry their index rather than their text. Reading the SSID back out of
 * the widget worked, but only by accident of child ordering, and it is the
 * pattern that produced a use-after-free once already.
 */
static void wifi_btn_event(lv_event_t *e) {
    int index = (int)(intptr_t)lv_event_get_user_data(e);

    if (index < 0 || index >= s_ap_count) return;
    ESP_LOGI(TAG, "selected %s (%d dBm)", s_aps[index].ssid, s_aps[index].rssi);
    ui_nav_show_wifi_password(s_aps[index].ssid);
}



static void back_cb(lv_event_t *e) { ui_nav_show_panel(); }

static void update_list_async(void *arg) {
    if (!list) return;

    if (spinner) {
        lv_obj_del(spinner);
        spinner = NULL;
    }

    s_ap_count = wifi_get_scan_results(s_aps, MAX_NETWORKS);

    for (int i = 0; i < s_ap_count; i++) {
        lv_obj_t *btn = lv_list_add_button(list, LV_SYMBOL_WIFI, s_aps[i].ssid);
        lv_obj_add_event_cb(btn, wifi_btn_event, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        /*
         * Signal on the right, in dBm. The list button is a flex row whose
         * text label already grows, so a trailing label is pushed right on its
         * own -- no alignment needed, and alignment would be ignored anyway.
         *
         * Plain digits rather than bar glyphs: the built-in Montserrat set is
         * ASCII plus LVGL's own symbols, so anything prettier risks rendering
         * as an empty box. An open network gets a warning, since that is the
         * unusual case worth flagging.
         */
        lv_obj_t *meta = lv_label_create(btn);
        if (s_aps[i].authmode == WIFI_AUTH_OPEN) {
            lv_label_set_text_fmt(meta, "%d " LV_SYMBOL_WARNING, s_aps[i].rssi);
        } else {
            lv_label_set_text_fmt(meta, "%d", s_aps[i].rssi);
        }
        lv_obj_set_style_text_color(meta, UI_COL_MUTED, 0);
    }

    if (!s_ap_count) lv_list_add_text(list, "No networks found");
}

static void on_scan_done(void) {
    /* Runs on the Wi-Fi task; hand the work to LVGL under its lock. */
    ui_nav_post(update_list_async, NULL);
}

static void create(void *arg) {
    ESP_LOGI(TAG, "Screen Create");

    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, UI_COL_BG, 0);
    lv_obj_set_style_text_color(scr, UI_COL_TEXT, 0);
    lv_obj_set_style_pad_all(scr, 6, 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(scr, 6, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "Select Wi-Fi network");
    lv_obj_set_style_text_font(title, UI_FONT_MEDIUM, 0);

    list = lv_list_create(scr);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_flex_grow(list, 1);
    lv_obj_set_style_bg_color(list, UI_COL_CARD, 0);
    lv_obj_set_style_border_width(list, 0, 0);

    spinner = lv_spinner_create(scr);
    lv_obj_set_size(spinner, 40, 40);

    /* Only offer a way out once there is something to go back to. */
    if (settings_have_wifi()) {
        lv_obj_t *back = lv_button_create(scr);
        lv_obj_set_size(back, LV_PCT(100), 36);
        lv_obj_set_style_bg_color(back, UI_COL_CARD, 0);
        lv_obj_add_event_cb(back, back_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *back_label = lv_label_create(back);
        lv_label_set_text(back_label, "Cancel");
        lv_obj_center(back_label);
    }

    if (wifi_scan(on_scan_done) != ESP_OK) {
        /* No SCAN_DONE will arrive, so stop the spinner now rather than
         * leaving the user watching it forever. */
        if (spinner) {
            lv_obj_del(spinner);
            spinner = NULL;
        }
        lv_list_add_text(list, "Could not start a scan");
    }
}

static void destroy(void) {
    list = NULL;
    spinner = NULL;
    s_ap_count = 0;
}

const ui_screen_t screen_wifi_list = {
    .create = create,
    .destroy = destroy,
};
