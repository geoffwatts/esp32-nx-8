#pragma once
#include "esp_err.h"
#include "lvgl.h"

esp_err_t hal_board_init(void);
esp_err_t hal_display_init(void);
lv_disp_t *hal_display_lvgl_register(void);
esp_err_t hal_touch_init(void);
esp_err_t hal_touch_lvgl_register(lv_disp_t *disp);

esp_err_t hal_lcd_brightness_set(int brightness_percent);
esp_err_t hal_lcd_rotate(lv_display_rotation_t dir);
