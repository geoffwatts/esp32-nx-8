#pragma once

#include "esp_lcd_touch.h"
#include "lvgl.h"

esp_err_t hal_touch_init(void);

esp_err_t hal_touch_lvgl_register(lv_disp_t *disp);
