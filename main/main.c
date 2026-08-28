#include <stdio.h>

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "nvs_flash.h"

#include "hal_common/hal.h"
#include "hardware.h"

#include "diag/diag.h"
#include "ha_mqtt/ha_mqtt.h"
#include "nx8_panel/nx8_panel.h"
#include "storage/settings.h"
#include "ui/ui.h"
#include "ui/ui_nav.h"
#include "wifi/wifi.h"

static const char *TAG = "MAIN";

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

static volatile bool s_link_up;

/*
 * Runs on the system event task, whose whole stack is
 * CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE (2304 bytes) and is shared with the
 * Wi-Fi and IP handlers. Starting the MQTT client from here would spend most
 * of that on one call chain, so just record the transition and let app_main's
 * loop -- which has a full task stack and nothing else to do -- act on it.
 */
static void on_link_change(bool connected) { s_link_up = connected; }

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
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
