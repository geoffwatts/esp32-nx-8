#pragma once
#include "esp_err.h"
#include "lvgl.h"

typedef struct {
    // General board bring-up (power rails, backlight GPIO, shared buses, etc.)
    esp_err_t (*board_init)(void);

    // Display
    esp_err_t (*display_init)(void);

    lv_disp_t * (*display_lvgl_register)(void);

    // Touch
    esp_err_t (*touch_init)(void);

    esp_err_t (*touch_lvgl_register)(lv_disp_t *disp);

    // Extra
    esp_err_t (*lcd_brightness_set)(int brightness_percent);

    esp_err_t (*lcd_rotate)(lv_display_rotation_t dir);
} hal_board_api_t;

// Returns the active board implementation (selected by compile flags / src filter)
const hal_board_api_t *hal_board_get(void);

void hal_board_register(const hal_board_api_t *api);
