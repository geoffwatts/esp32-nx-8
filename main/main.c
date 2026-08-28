#include <stdio.h>

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "nvs_flash.h"

#include "hal_common/hal.h"
#include "hardware.h"

#include "nx8_panel/nx8_panel.h"
#include "storage/settings.h"
#include "ui/ui.h"
#include "ui/ui_nav.h"
#include "wifi/wifi.h"

static const char *TAG = "MAIN";

/** Bring up the keypad bus and restore the stored user code. */
static void start_panel(void) {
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
        return;
    }

    if (settings_load_code(code) && code[0]) {
        if (nx8_panel_set_code(code) != ESP_OK) {
            ESP_LOGW(TAG, "stored alarm code is not usable; clearing it");
            settings_clear_code();
        }
    }
}

void app_main(void) {
    /* ---- 1. Hardware and board bring-up ---- */
    ESP_ERROR_CHECK(hal_board_init());
    hal_lcd_brightness_set(100);

    ESP_ERROR_CHECK(hal_display_init());
    ESP_ERROR_CHECK(hal_touch_init());

    lv_display_t *disp = hal_display_lvgl_register();
    if (!disp) {
        ESP_LOGE(TAG, "Failed to register LVGL display");
        return;
    }
    ESP_ERROR_CHECK(hal_touch_lvgl_register(disp));

    /* ---- 2. Storage ---- */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }
    settings_init();

    /* ---- 3. Keypad bus ----
     * Started before the network so the panel keeps answering supervision
     * polls and tracking state even with no Wi-Fi or broker reachable. */
    start_panel();

    /* ---- 4. UI ---- */
    ui_init();
    ui_nav_show_boot();

    /* ---- 5. Network ---- */
    wifi_init();

    if (settings_have_wifi()) {
        ESP_LOGI(TAG, "Wi-Fi credentials found; connecting");
        ui_nav_show_wifi_connect();
    } else {
        ESP_LOGI(TAG, "No Wi-Fi credentials; showing setup");
        ui_nav_show_wifi_list();
    }

    /* LVGL runs on its own task inside esp_lvgl_port, so nothing to pump here. */
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
