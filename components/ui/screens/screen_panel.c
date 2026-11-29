#include "ui/screens/screen_panel.h"

#include <stdio.h>
#include <string.h>

#include <esp_log.h>

#include "ha_mqtt/ha_mqtt.h"
#include "lvgl.h"
#include "nx8_panel/nx8_panel.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"
#include "wifi/wifi.h"

static const char *TAG = "screen_panel";

/* How long a rejected arm/disarm message stays on screen. */
#define MESSAGE_MS 3000

/* How long to show "sending" before admitting the panel never reacted. A
 * command waits for a free bus slot and may be retried, so this is generous. */
#define PENDING_MS 12000

static lv_obj_t *status_card;
static lv_obj_t *state_label;
static lv_obj_t *detail_label;
static lv_obj_t *message_label;
static lv_obj_t *link_label;
static lv_obj_t *zone_wrap;
static lv_obj_t *zone_chip[NX8_LEGACY_ZONE_COUNT];
static lv_obj_t *zone_summary;
static lv_timer_t *message_timer;

/* What we asked for and when, so the user sees something happen immediately
 * rather than tapping again because nothing moved. */
static const char *pending_action;
static uint32_t pending_since;
static nx8_arm_state_t last_state = NX8_ARM_UNKNOWN;

static lv_color_t state_color(nx8_arm_state_t state) {
    switch (state) {
        case NX8_ARM_DISARMED:   return UI_COL_DISARMED;
        case NX8_ARM_ARMED_AWAY:
        case NX8_ARM_ARMED_STAY: return UI_COL_ARMED;
        case NX8_ARM_ARMING:
        case NX8_ARM_PENDING:    return UI_COL_PENDING;
        case NX8_ARM_TRIGGERED:  return UI_COL_ALARM;
        default:                 return UI_COL_UNKNOWN;
    }
}

static void clear_message(lv_timer_t *timer) {
    if (message_label) lv_label_set_text(message_label, "");
    message_timer = NULL;
}

static void show_message(const char *text) {
    if (!message_label) return;
    pending_action = NULL;
    lv_obj_set_style_text_color(message_label, UI_COL_PENDING, 0);
    lv_label_set_text(message_label, text);
    if (message_timer) lv_timer_del(message_timer);
    message_timer = lv_timer_create(clear_message, MESSAGE_MS, NULL);
    lv_timer_set_repeat_count(message_timer, 1);
}

static void begin_pending(const char *what) {
    pending_action = what;
    pending_since = lv_tick_get();
    if (message_label) {
        lv_label_set_text_fmt(message_label, "%s ...", what);
        lv_obj_set_style_text_color(message_label, UI_COL_TEXT, 0);
    }
}

static void end_pending(void) {
    pending_action = NULL;
    if (message_label) lv_label_set_text(message_label, "");
}

static void do_arm(bool away) {
    esp_err_t err = away ? nx8_panel_arm_away(NX8_SRC_TOUCH) : nx8_panel_arm_stay(NX8_SRC_TOUCH);

    if (err != ESP_OK) show_message(nx8_panel_error_text(err));
    else begin_pending(away ? "Arming away" : "Arming stay");
}

static void confirm_no_cb(lv_event_t *e) { lv_msgbox_close_async(lv_event_get_user_data(e)); }

static void confirm_away_cb(lv_event_t *e) {
    do_arm(true);
    lv_msgbox_close_async(lv_event_get_user_data(e));
}

static void confirm_stay_cb(lv_event_t *e) {
    do_arm(false);
    lv_msgbox_close_async(lv_event_get_user_data(e));
}

/*
 * Arming asks first.
 *
 * These buttons sit at the bottom of a screen that appears on its own at
 * start-up, seconds after the touch controller initialises, and one tap used to
 * arm the building. Disarming stays a single tap: making that harder is the
 * dangerous direction.
 */
static void confirm_arm(bool away) {
    lv_obj_t *box = lv_msgbox_create(NULL);

    lv_msgbox_add_title(box, away ? "Arm away?" : "Arm stay?");
    lv_msgbox_add_text(box, "The panel will start its exit delay.");

    lv_obj_t *no = lv_msgbox_add_footer_button(box, "Cancel");
    lv_obj_add_event_cb(no, confirm_no_cb, LV_EVENT_CLICKED, box);

    lv_obj_t *yes = lv_msgbox_add_footer_button(box, away ? "Arm away" : "Arm stay");
    lv_obj_set_style_bg_color(yes, UI_COL_ARMED, 0);
    lv_obj_add_event_cb(yes, away ? confirm_away_cb : confirm_stay_cb, LV_EVENT_CLICKED, box);

    lv_obj_center(box);
}

static void arm_away_cb(lv_event_t *e) { confirm_arm(true); }

static void arm_stay_cb(lv_event_t *e) { confirm_arm(false); }

static void disarm_cb(lv_event_t *e) {
    esp_err_t err = nx8_panel_disarm(NX8_SRC_TOUCH);
    if (err == ESP_ERR_NOT_ALLOWED) {
        /* No code stored yet, so send the user somewhere useful. */
        ui_nav_show_code_setup();
        return;
    }
    if (err != ESP_OK) show_message(nx8_panel_error_text(err));
    else begin_pending("Disarming");
}

static void settings_cb(lv_event_t *e) { ui_nav_show_settings(); }

/** A flat, evenly spaced action button. */
static lv_obj_t *action_button(lv_obj_t *parent, const char *text, lv_color_t color, lv_event_cb_t cb) {
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_flex_grow(btn, 1);
    lv_obj_set_height(btn, LV_PCT(100));
    lv_obj_set_style_bg_color(btn, color, 0);
    lv_obj_set_style_radius(btn, 6, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_center(label);
    return btn;
}

static void update_link_label(void) {
    char ip[16];
    if (!link_label) return;

    if (!wifi_is_connected()) {
        lv_label_set_text(link_label, LV_SYMBOL_WARNING " offline");
        lv_obj_set_style_text_color(link_label, UI_COL_PENDING, 0);
    } else if (ha_mqtt_is_connected()) {
        wifi_get_ip(ip, sizeof(ip));
        lv_label_set_text_fmt(link_label, LV_SYMBOL_WIFI " %s", ip);
        lv_obj_set_style_text_color(link_label, UI_COL_MUTED, 0);
    } else {
        lv_label_set_text(link_label, LV_SYMBOL_WIFI " no broker");
        lv_obj_set_style_text_color(link_label, UI_COL_PENDING, 0);
    }
}

/* Large panels use one scrollable label instead of allocating 256 widgets. */
static void refresh_zone_summary(const nx8_panel_status_t *st) {
    static char text[NX8_MAX_ZONES * sizeof("Zone 128: active, bypassed\n")];
    size_t used = 0;

    if (st->bus_ok) {
        for (int zone = 1; zone <= nx8_panel_zone_count(); zone++) {
            bool active = nx8_panel_zone_open(st, zone);
            bool bypassed = nx8_panel_zone_bypassed(st, zone);
            if (!active && !bypassed) continue;
            const char *state = active ? (bypassed ? "active, bypassed" : "active") : "bypassed";
            int n = snprintf(text + used, sizeof(text) - used, "%sZone %d: %s",
                             used ? "\n" : "", zone, state);
            if (n < 0) break;
            if ((size_t)n >= sizeof(text) - used) {
                used = sizeof(text) - 1;
                break;
            }
            used += (size_t)n;
        }
    }
    const char *display = used ? text : st->bus_ok ? "No zone activity reported" : "Zone status unavailable";
    if (strcmp(lv_label_get_text(zone_summary), display) != 0) lv_label_set_text(zone_summary, display);
    lv_obj_set_style_text_color(zone_summary, used ? UI_COL_TEXT : UI_COL_MUTED, 0);
}

static void refresh(const nx8_panel_status_t *st) {
    if (!state_label) return;

    lv_obj_set_style_bg_color(status_card, state_color(st->state), 0);
    lv_label_set_text(state_label, nx8_arm_state_name(st->state));

    if (!st->bus_ok) {
        lv_label_set_text(detail_label, "No keypad bus");
    } else if (st->state == NX8_ARM_TRIGGERED) {
        lv_label_set_text(detail_label, st->siren ? "Siren sounding" : "Alarm memory");
    } else if (st->ready_to_arm) {
        lv_label_set_text(detail_label, "Ready to arm");
    } else {
        lv_label_set_text(detail_label, "Not ready - zone open");
    }

    if (zone_summary) {
        refresh_zone_summary(st);
    } else {
        for (int zone = 1; zone <= nx8_panel_zone_count(); zone++) {
            lv_color_t color = UI_COL_ZONE_SHUT;
            if (nx8_panel_zone_bypassed(st, zone)) color = UI_COL_ZONE_BYP;
            else if (nx8_panel_zone_open(st, zone)) color = UI_COL_ZONE_OPEN;
            lv_obj_set_style_bg_color(zone_chip[zone - 1], color, 0);
        }
    }

    update_link_label();
}

static void on_status(const nx8_panel_status_t *status) {
    /* The panel actually moved, so whatever we asked for has landed. */
    if (pending_action && status->state != last_state) end_pending();
    last_state = status->state;
    refresh(status);
}

/*
 * Wi-Fi and broker state change without the alarm changing, so the header
 * needs its own pulse -- it used to sit on a stale IP indefinitely whenever
 * the panel was quiet. Also expires a pending action that went nowhere.
 */
static void on_tick(void) {
    update_link_label();

    if (pending_action && lv_tick_elaps(pending_since) > PENDING_MS) {
        show_message("No response from panel");
    }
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

    /* --- header ------------------------------------------------------- */
    lv_obj_t *header = lv_obj_create(scr);
    lv_obj_remove_style_all(header);
    lv_obj_set_size(header, LV_PCT(100), 28);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *gear = lv_button_create(header);
    lv_obj_set_size(gear, 40, 28);
    lv_obj_set_style_bg_color(gear, UI_COL_CARD, 0);
    lv_obj_add_event_cb(gear, settings_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *gear_label = lv_label_create(gear);
    lv_label_set_text(gear_label, LV_SYMBOL_SETTINGS);
    lv_obj_center(gear_label);

    link_label = lv_label_create(header);
    lv_label_set_text(link_label, "");

    /* --- status card -------------------------------------------------- */
    status_card = lv_obj_create(scr);
    lv_obj_remove_style_all(status_card);
    lv_obj_set_size(status_card, LV_PCT(100), 78);
    lv_obj_set_style_radius(status_card, 8, 0);
    lv_obj_set_style_bg_opa(status_card, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(status_card, UI_COL_UNKNOWN, 0);
    lv_obj_set_flex_flow(status_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(status_card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(status_card, LV_OBJ_FLAG_SCROLLABLE);

    state_label = lv_label_create(status_card);
    lv_obj_set_style_text_font(state_label, UI_FONT_LARGE, 0);
    lv_obj_set_style_text_color(state_label, lv_color_white(), 0);
    lv_label_set_text(state_label, "...");

    detail_label = lv_label_create(status_card);
    lv_obj_set_style_text_color(detail_label, lv_color_white(), 0);
    lv_label_set_text(detail_label, "Waiting for panel");

    message_label = lv_label_create(scr);
    lv_obj_set_width(message_label, LV_PCT(100));
    lv_obj_set_style_text_align(message_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(message_label, UI_COL_PENDING, 0);
    lv_label_set_text(message_label, "");

    /* --- zones -------------------------------------------------------- */
    zone_wrap = lv_obj_create(scr);
    lv_obj_remove_style_all(zone_wrap);
    lv_obj_set_width(zone_wrap, LV_PCT(100));
    lv_obj_set_flex_grow(zone_wrap, 1);
    lv_obj_set_style_pad_row(zone_wrap, 5, 0);
    lv_obj_set_style_pad_column(zone_wrap, 5, 0);

    /* Eight zones fit; a zone expander takes it past that, and
     * lv_obj_remove_style_all() above left no scrollbar to hint at it. */
    lv_obj_set_scroll_dir(zone_wrap, LV_DIR_VER);
    lv_obj_set_style_bg_opa(zone_wrap, LV_OPA_TRANSP, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(zone_wrap, UI_COL_MUTED, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(zone_wrap, LV_OPA_50, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(zone_wrap, 4, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(zone_wrap, 2, LV_PART_SCROLLBAR);

    if (nx8_panel_zone_count() > NX8_LEGACY_ZONE_COUNT) {
        lv_obj_set_flex_flow(zone_wrap, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_all(zone_wrap, 4, 0);
        zone_summary = lv_label_create(zone_wrap);
        lv_obj_set_width(zone_summary, LV_PCT(100));
        lv_label_set_long_mode(zone_summary, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_line_space(zone_summary, 6, 0);
    } else {
        lv_obj_set_flex_flow(zone_wrap, LV_FLEX_FLOW_ROW_WRAP);
        for (int z = 0; z < nx8_panel_zone_count(); z++) {
            lv_obj_t *chip = lv_obj_create(zone_wrap);
            lv_obj_remove_style_all(chip);
            lv_obj_set_size(chip, 52, 34);
            lv_obj_set_style_radius(chip, 6, 0);
            lv_obj_set_style_bg_opa(chip, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(chip, UI_COL_ZONE_SHUT, 0);
            lv_obj_clear_flag(chip, LV_OBJ_FLAG_SCROLLABLE);

            lv_obj_t *label = lv_label_create(chip);
            lv_label_set_text_fmt(label, "Z%d", z + 1);
            lv_obj_set_style_text_color(label, UI_COL_TEXT, 0);
            lv_obj_center(label);

            zone_chip[z] = chip;
        }
    }

    /* --- actions ------------------------------------------------------ */
    lv_obj_t *actions = lv_obj_create(scr);
    lv_obj_remove_style_all(actions);
    lv_obj_set_size(actions, LV_PCT(100), 48);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(actions, 6, 0);

    action_button(actions, "Away", UI_COL_ARMED, arm_away_cb);
    action_button(actions, "Stay", UI_COL_ARMED, arm_stay_cb);
    action_button(actions, "Disarm", UI_COL_DISARMED, disarm_cb);

    nx8_panel_status_t status;
    nx8_panel_get_status(&status);
    refresh(&status);
}

static void destroy(void) {
    if (message_timer) {
        lv_timer_del(message_timer);
        message_timer = NULL;
    }
    pending_action = NULL;
    for (int z = 0; z < NX8_LEGACY_ZONE_COUNT; z++) zone_chip[z] = NULL;
    zone_summary = NULL;
    status_card = NULL;
    state_label = NULL;
    detail_label = NULL;
    message_label = NULL;
    link_label = NULL;
    zone_wrap = NULL;
}

const ui_screen_t screen_panel = {
    .create = create,
    .destroy = destroy,
    .on_status = on_status,
    .on_tick = on_tick,
};
