#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "nvs_flash.h"

#include "hal_common/hal.h"
#include "hardware.h"

#include "esp_app_desc.h"
#include "esp_core_dump.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_task_wdt.h"

#include "diag/diag.h"
#include "evlog/evlog.h"
#include "netcli/netcli.h"
#include "ota/ota.h"
#include "timesync/timesync.h"
#include "ha_mqtt/ha_mqtt.h"
#include "nx8_panel/nx8_panel.h"
#include "storage/settings.h"
#include "ui/ui.h"
#include "ui/ui_nav.h"
#include "wifi/wifi.h"

static const char *TAG = "MAIN";

/* How long an image gets to prove itself without a network before we keep it
 * anyway. Long enough that anything badly broken has already crashed. */
#define NX8_IMAGE_TRIAL_MS (5 * 60 * 1000)

static volatile bool s_link_up;
static bool s_image_on_trial;

static const char *reset_reason_name(esp_reset_reason_t reason) {
    switch (reason) {
        case ESP_RST_POWERON:  return "power-on";
        case ESP_RST_EXT:      return "external reset";
        case ESP_RST_SW:       return "software restart";
        case ESP_RST_PANIC:    return "PANIC";
        case ESP_RST_INT_WDT:  return "interrupt watchdog";
        case ESP_RST_TASK_WDT: return "task watchdog";
        case ESP_RST_WDT:      return "watchdog";
        case ESP_RST_BROWNOUT: return "BROWNOUT";
        case ESP_RST_DEEPSLEEP: return "deep sleep";
        case ESP_RST_SDIO:     return "sdio";
        default:               return "unknown";
    }
}

/**
 * Explain the previous run.
 *
 * A device on a wall reboots unobserved. Without this the only evidence was a
 * panic message on a serial port nobody was watching, so "it restarts
 * sometimes" had nowhere to go.
 */
static void report_last_run(void) {
    esp_reset_reason_t reason = esp_reset_reason();
    const esp_app_desc_t *app = esp_app_get_description();

    evlog_add(EVLOG_BOOT, "%s, fw %s", reset_reason_name(reason), app ? app->version : "?");

    if (esp_core_dump_image_check() == ESP_OK) {
        /* On the heap, not the stack: the summary carries a backtrace array,
         * and this runs on the main task, whose stack is modest. ESP-IDF's own
         * documentation for this call allocates it the same way. */
        esp_core_dump_summary_t *summary = malloc(sizeof(*summary));

        if (summary && esp_core_dump_get_summary(summary) == ESP_OK) {
            ESP_LOGE(TAG, "core dump from previous run: task '%s' pc 0x%08" PRIx32,
                     summary->exc_task, summary->exc_pc);
            evlog_add(EVLOG_CRASH, "%s pc=0x%08" PRIx32, summary->exc_task, summary->exc_pc);
        } else {
            evlog_add(EVLOG_CRASH, "core dump present, unreadable");
        }
        free(summary);
        /* Left in flash on purpose: `espcoredump.py info_corefile` can decode
         * it against the ELF long after the fact. */
    }

    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGW(TAG, "running a new image on trial; it must prove itself");
        s_image_on_trial = true;
    }
}

/*
 * Decide whether to keep a freshly installed image.
 *
 * An image that is never confirmed is rolled back by the bootloader on the next
 * boot. The bar used to be "app_main started", which is far too low for a device
 * reachable only over the network: a build that broke Wi-Fi would confirm itself
 * and take remote access with it. The bar is now "the network came up", so a
 * build that cannot be reached is undone by a power cycle.
 *
 * A genuinely offline but working device still keeps the image, after a wait
 * long enough that a broken one would have crashed by now.
 */
static void confirm_image_if_proven(void) {
    if (!s_image_on_trial) return;

    const char *why;
    if (s_link_up) {
        why = "network up";
    } else if (esp_timer_get_time() > (int64_t)NX8_IMAGE_TRIAL_MS * 1000) {
        why = "ran without network long enough";
    } else {
        return;
    }

    if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
        s_image_on_trial = false;
        ESP_LOGW(TAG, "image confirmed (%s)", why);
        evlog_add(EVLOG_OTA, "update confirmed: %s (%s)", ota_running_version(), why);
    }
}

/** Bring up the keypad bus and restore the stored user code. */
static esp_err_t start_panel(void) {
    nx8_panel_config_t cfg = NX8_PANEL_DEFAULT_CONFIG();
    char code[SETTINGS_CODE_LEN] = "";

    cfg.bus.rx_gpio = NX8_BUS_RX;
    cfg.bus.tx_gpio = NX8_BUS_TX;
    cfg.bus.rx_inverted = NX8_BUS_RX_INVERTED;
    cfg.bus.tx_inverted = NX8_BUS_TX_INVERTED;
    cfg.bus.tx_open_drain = NX8_BUS_TX_OPEN_DRAIN;
    cfg.keypad_addr = NX8_KEYPAD_ADDR;
    cfg.zone_count = NX8_ZONE_COUNT;

    esp_err_t err = nx8_panel_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nx8_panel_init failed: %s", esp_err_to_name(err));
        return err;
    }

    if (settings_load_code(code) && code[0]) {
        if (nx8_panel_set_code(code) != ESP_OK) {
            ESP_LOGW(TAG, "stored alarm code is not usable; clearing it");
            settings_clear_code();
        }
    }
    return ESP_OK;
}

/*
 * Runs on the system event task, whose whole stack is
 * CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE (2304 bytes) and is shared with the
 * Wi-Fi and IP handlers. Starting the MQTT client from here would spend most
 * of that on one call chain, so just record the transition and let app_main's
 * loop -- which has a full task stack and nothing else to do -- act on it.
 */
static void on_link_change(bool connected) {
    if (connected != s_link_up) {
        char ip[16] = "";
        evlog_add(EVLOG_NET, connected ? "wifi up %s" : "wifi down",
                  wifi_get_ip(ip, sizeof(ip)) ? ip : "");
    }
    s_link_up = connected;
}

/** Bring up the network console once there is a network to serve it on. */
static void start_console_if_ready(void) {
    static bool started;

    if (started || !s_link_up) return;
    timesync_start();
    if (netcli_start(CONFIG_NX8_CONSOLE_PORT) == ESP_OK) {
        started = true;
        evlog_add(EVLOG_NET, "console on port %d", CONFIG_NX8_CONSOLE_PORT);
    }
}

/** Start the broker once the link is up, however many attempts that took. */
static void start_mqtt_if_ready(void) {
    static bool started;

    if (started || !s_link_up) return;

    ha_mqtt_config_t cfg;
    ha_mqtt_default_config(&cfg);
    if (!settings_load_mqtt(cfg.uri, cfg.username, cfg.password)) return;

    esp_err_t err = ha_mqtt_start(&cfg);
    if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
        started = true;
        return;
    }
    ESP_LOGE(TAG, "ha_mqtt_start failed: %s", esp_err_to_name(err));
}

void app_main(void) {
    /*
     * Order matters. Storage and the keypad bus come first because neither
     * needs the display, and answering the panel's supervision polls is this
     * device's one job that must survive everything else failing. A dead LCD
     * connector used to return from app_main before the bus was ever started,
     * so the alarm reported the keypad missing over a cosmetic fault.
     */

    /* ---- 0. Log capture ----
     * First, so start-up problems below are in the buffer to read back later
     * from the screen. */
    esp_err_t diag_err = diag_init(CONFIG_NX8_LOG_RING_BYTES);
    if (diag_err != ESP_OK) {
        ESP_LOGW(TAG, "log capture unavailable: %s", esp_err_to_name(diag_err));
    }
    if (evlog_init() != ESP_OK) {
        ESP_LOGW(TAG, "persistent event log unavailable");
    }
    report_last_run();
    ota_init();

    /* ---- 1. Storage ---- */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS needs erasing (%s)", esp_err_to_name(ret));
        if (nvs_flash_erase() == ESP_OK) ret = nvs_flash_init();
    }
    if (ret != ESP_OK) ESP_LOGE(TAG, "nvs_flash_init failed: %s", esp_err_to_name(ret));
    settings_init();

    /* ---- 2. Keypad bus ---- */
    esp_err_t panel_err = start_panel();

    /* ---- 3. Display, touch and LVGL ---- */
    bool have_display = hal_board_init() == ESP_OK;
    if (have_display) {
        hal_lcd_brightness_set(100);
        have_display = hal_display_init() == ESP_OK;
    }

    lv_display_t *disp = have_display ? hal_display_lvgl_register() : NULL;
    if (!disp) {
        /* Headless is degraded but still useful: the bus keeps running and the
         * panel keeps seeing an enrolled keypad. */
        ESP_LOGE(TAG, "no display; continuing headless");
        have_display = false;
    } else {
        if (hal_touch_init() != ESP_OK || hal_touch_lvgl_register(disp) != ESP_OK) {
            ESP_LOGE(TAG, "touch unavailable; display is read-only");
        }
        ui_init();
        ui_nav_show_boot();
    }

    /* ---- 4. Network ---- */
    wifi_init();
    wifi_set_link_cb(on_link_change);

    if (settings_have_wifi()) {
        ESP_LOGI(TAG, "Wi-Fi credentials found; connecting");
        if (have_display) ui_nav_show_wifi_connect();
        else wifi_connect(NULL);
    } else {
        ESP_LOGI(TAG, "No Wi-Fi credentials; showing setup");
        if (have_display) ui_nav_show_wifi_list();
    }

    if (panel_err != ESP_OK) {
        ESP_LOGE(TAG, "keypad bus is DOWN (%s) -- this device is not acting as a keypad",
                 esp_err_to_name(panel_err));
    }
    if (!settings_is_ready()) {
        ESP_LOGE(TAG, "settings storage is unavailable; nothing will be remembered");
    }

    /* LVGL runs on its own task inside esp_lvgl_port, so nothing to pump here. */
    while (1) {
        start_mqtt_if_ready();
        start_console_if_ready();
        confirm_image_if_proven();
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
