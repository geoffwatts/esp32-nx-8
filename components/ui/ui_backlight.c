#include "ui/ui_backlight.h"

#include <esp_log.h>

#include "esp_lvgl_port.h"
#include "hal_common/hal.h"
#include "lvgl.h"
#include "ui/ui_nav.h"

static const char *TAG = "ui_backlight";

#define POLL_MS 1000

static lv_timer_t *s_timer;
static lv_obj_t *s_wake_shield;
static int s_level = -1;
static bool s_alert;

/** Only touch the hardware when the level actually changes. */
static void set_level(int percent) {
    if (percent == s_level) return;
    s_level = percent;
    hal_lcd_brightness_set(percent);
}

/*
 * While asleep, a transparent sheet covers everything.
 *
 * Without it the touch that wakes the panel also lands on whatever is beneath
 * it, and on the keypad screen that is a single-tap Disarm. Waking a dark panel
 * would disarm the house. The sheet takes the first touch, removes itself, and
 * lets the second one through.
 */
static void wake_cb(lv_event_t *e) {
    ui_backlight_wake();
}

static void shield_show(bool on) {
    if (on && !s_wake_shield) {
        s_wake_shield = lv_obj_create(lv_layer_top());
        lv_obj_remove_style_all(s_wake_shield);
        lv_obj_set_size(s_wake_shield, LV_PCT(100), LV_PCT(100));
        lv_obj_add_flag(s_wake_shield, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(s_wake_shield, wake_cb, LV_EVENT_PRESSED, NULL);
    } else if (!on && s_wake_shield) {
        lv_obj_del(s_wake_shield);
        s_wake_shield = NULL;
    }
}

static void tick(lv_timer_t *timer) {
    if (s_alert) {
        shield_show(false);
        set_level(100);
        return;
    }

    uint32_t idle_s = lv_display_get_inactive_time(NULL) / 1000;

    if (CONFIG_NX8_BACKLIGHT_OFF_S && idle_s >= (uint32_t)CONFIG_NX8_BACKLIGHT_OFF_S) {
        shield_show(true);
        set_level(0);
    } else if (idle_s >= (uint32_t)CONFIG_NX8_BACKLIGHT_DIM_S) {
        shield_show(false);
        set_level(CONFIG_NX8_BACKLIGHT_DIM_PCT);
    } else {
        shield_show(false);
        set_level(100);
    }
}

static void wake_async(void *arg) {
    lv_display_trigger_activity(NULL);
    shield_show(false);
    set_level(100);
}

void ui_backlight_wake(void) { ui_nav_post(wake_async, NULL); }

void ui_backlight_alert(bool on) {
    s_alert = on;
    if (on) ui_backlight_wake();
}

void ui_backlight_init(void) {
    bool locked = lvgl_port_lock(0);

    if (!s_timer) s_timer = lv_timer_create(tick, POLL_MS, NULL);
    set_level(100);
    lv_display_trigger_activity(NULL);
    if (locked) lvgl_port_unlock();

    ESP_LOGI(TAG, "dim after %ds, sleep after %ds", CONFIG_NX8_BACKLIGHT_DIM_S,
             CONFIG_NX8_BACKLIGHT_OFF_S);
}
