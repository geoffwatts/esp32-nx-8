#include "ui/screens/screen_diagnostics.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>

#include <esp_log.h>

#include "diag/diag.h"
#include "ha_mqtt/ha_mqtt.h"
#include "lvgl.h"
#include "nx8_bus/nx8_bus.h"
#include "esp_system.h"
#include "evlog/evlog.h"
#include "nx8_panel/nx8_panel.h"
#include "ota/ota.h"
#include "ui/ui_nav.h"
#include "ui/ui_theme.h"

static const char *TAG = "screen_diagnostics";

/* Counters move continuously, so the page refreshes rather than showing
 * whatever happened to be true when it was opened. */

typedef struct {
    const char *label;
    lv_obj_t *value;
} stat_row_t;

enum {
    ROW_MESSAGES, ROW_CRC, ROW_RESYNC, ROW_TIMEOUT,
    ROW_POLLS, ROW_POLL_FAIL,
    ROW_SENT, ROW_ABANDONED,
    ROW_FRAMING, ROW_OVERRUN, ROW_TX_TIMEOUT, ROW_RX_RESTART,
    ROW_MQTT,
    ROW_LOG,
    ROW_VERSION,
    ROW_RESET,
    ROW_EVENTS,
    ROW_COUNT,
};

static stat_row_t s_rows[ROW_COUNT] = {
    [ROW_MESSAGES]   = {"Messages"},
    [ROW_CRC]        = {"CRC failures"},
    [ROW_RESYNC]     = {"Resyncs"},
    [ROW_TIMEOUT]    = {"Truncated"},
    [ROW_POLLS]      = {"Polls answered"},
    [ROW_POLL_FAIL]  = {"Polls missed"},
    [ROW_SENT]       = {"Commands sent"},
    [ROW_ABANDONED]  = {"Commands given up"},
    [ROW_FRAMING]    = {"Framing errors"},
    [ROW_OVERRUN]    = {"Queue overruns"},
    [ROW_TX_TIMEOUT] = {"TX timeouts"},
    [ROW_RX_RESTART] = {"RX restarts"},
    [ROW_MQTT]       = {"MQTT ok / lost"},
    [ROW_LOG]        = {"Log buffered"},
    [ROW_VERSION]    = {"Firmware"},
    [ROW_RESET]      = {"Last restart"},
    [ROW_EVENTS]     = {"Events stored"},
};

static lv_obj_t *trace_switch;

static void set_row(int row, const char *fmt, ...) {
    char buf[32];
    va_list ap;

    if (!s_rows[row].value) return;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    lv_label_set_text(s_rows[row].value, buf);
}

static void refresh(void) {
    nx8_panel_diag_t panel;
    nx8_bus_stats_t bus;
    ha_mqtt_stats_t mqtt;

    nx8_panel_get_diag(&panel);
    nx8_bus_get_stats(&bus);
    ha_mqtt_get_stats(&mqtt);

    set_row(ROW_MESSAGES, "%" PRIu32, panel.messages);
    set_row(ROW_CRC, "%" PRIu32, panel.crc_failures);
    set_row(ROW_RESYNC, "%" PRIu32, panel.resyncs);
    set_row(ROW_TIMEOUT, "%" PRIu32, panel.timeouts);
    set_row(ROW_POLLS, "%" PRIu32, panel.poll_acks);
    set_row(ROW_POLL_FAIL, "%" PRIu32, panel.poll_ack_failures);
    set_row(ROW_SENT, "%" PRIu32, panel.commands_sent);
    set_row(ROW_ABANDONED, "%" PRIu32, panel.commands_abandoned);
    set_row(ROW_FRAMING, "%" PRIu32, bus.framing_errors);
    set_row(ROW_OVERRUN, "%" PRIu32, bus.queue_overruns);
    set_row(ROW_TX_TIMEOUT, "%" PRIu32, bus.tx_timeouts);
    set_row(ROW_RX_RESTART, "%" PRIu32 " / %" PRIu32, bus.rx_restarts, bus.rx_restart_needed);
    set_row(ROW_MQTT, "%" PRIu32 " / %" PRIu32, mqtt.published, mqtt.dropped);
    set_row(ROW_LOG, "%u B", (unsigned)diag_log_size());
    set_row(ROW_VERSION, "%s", ota_running_version());

    switch (esp_reset_reason()) {
        case ESP_RST_POWERON:  set_row(ROW_RESET, "power-on"); break;
        case ESP_RST_SW:       set_row(ROW_RESET, "software"); break;
        case ESP_RST_PANIC:    set_row(ROW_RESET, "PANIC"); break;
        case ESP_RST_TASK_WDT: set_row(ROW_RESET, "task watchdog"); break;
        case ESP_RST_INT_WDT:  set_row(ROW_RESET, "int watchdog"); break;
        case ESP_RST_BROWNOUT: set_row(ROW_RESET, "BROWNOUT"); break;
        case ESP_RST_EXT:      set_row(ROW_RESET, "reset pin"); break;
        default:               set_row(ROW_RESET, "other"); break;
    }

    uint32_t stored = 0, dropped = 0;
    evlog_get_stats(&stored, &dropped);
    set_row(ROW_EVENTS, "%" PRIu32 " / %" PRIu32 " lost", stored, dropped);
}

static void trace_cb(lv_event_t *e) {
    bool on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    nx8_panel_set_trace(on);
    ESP_LOGI(TAG, "bus trace turned %s from the screen", on ? "on" : "off");
}

static void log_cb(lv_event_t *e) { ui_nav_show_log(); }
static void events_cb(lv_event_t *e) { ui_nav_show_events(); }
static void back_cb(lv_event_t *e) { ui_nav_back(); }

static void add_row(lv_obj_t *parent, int row) {
    lv_obj_t *line = lv_obj_create(parent);
    lv_obj_remove_style_all(line);
    lv_obj_set_size(line, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(line, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    lv_obj_t *key = lv_label_create(line);
    lv_label_set_text(key, s_rows[row].label);
    lv_obj_set_style_text_color(key, UI_COL_MUTED, 0);

    s_rows[row].value = lv_label_create(line);
    lv_label_set_text(s_rows[row].value, "-");
    lv_obj_set_style_text_color(s_rows[row].value, UI_COL_TEXT, 0);
}

static void create(void *arg) {
    ESP_LOGI(TAG, "Screen Create");

    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_pad_all(scr, 6, 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(scr, 5, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "Diagnostics");
    lv_obj_set_style_text_font(title, UI_FONT_MEDIUM, 0);

    /* Trace toggle first: it is the reason to be on this screen. */
    lv_obj_t *trace_row = lv_obj_create(scr);
    lv_obj_remove_style_all(trace_row);
    lv_obj_set_size(trace_row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(trace_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(trace_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    lv_obj_t *trace_label = lv_label_create(trace_row);
    lv_label_set_text(trace_label, "Trace bus traffic");

    trace_switch = lv_switch_create(trace_row);
    if (nx8_panel_trace_enabled()) lv_obj_add_state(trace_switch, LV_STATE_CHECKED);
    lv_obj_add_event_cb(trace_switch, trace_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *stats = lv_obj_create(scr);
    lv_obj_set_width(stats, LV_PCT(100));
    lv_obj_set_flex_grow(stats, 1);
    lv_obj_set_style_bg_color(stats, UI_COL_CARD, 0);
    lv_obj_set_style_border_width(stats, 0, 0);
    lv_obj_set_style_pad_all(stats, 8, 0);
    lv_obj_set_flex_flow(stats, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(stats, 3, 0);

    for (int i = 0; i < ROW_COUNT; i++) add_row(stats, i);

    lv_obj_t *row = lv_obj_create(scr);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), 38);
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

    lv_obj_t *log = lv_button_create(row);
    lv_obj_set_flex_grow(log, 1);
    lv_obj_set_height(log, LV_PCT(100));
    lv_obj_add_event_cb(log, log_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *log_label = lv_label_create(log);
    lv_label_set_text(log_label, "Log");
    lv_obj_center(log_label);

    lv_obj_t *events = lv_button_create(row);
    lv_obj_set_flex_grow(events, 1);
    lv_obj_set_height(events, LV_PCT(100));
    lv_obj_add_event_cb(events, events_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *events_label = lv_label_create(events);
    lv_label_set_text(events_label, "Events");
    lv_obj_center(events_label);

    refresh();
}

static void destroy(void) {
    for (int i = 0; i < ROW_COUNT; i++) s_rows[i].value = NULL;
    trace_switch = NULL;
}

const ui_screen_t screen_diagnostics = {
    .create = create,
    .destroy = destroy,
    .on_tick = refresh,
};
