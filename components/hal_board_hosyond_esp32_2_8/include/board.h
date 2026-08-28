#pragma once

#include <esp_err.h>
#include <lvgl.h>

#include "board_api.h"

/**
 * @brief Return the current board API
 * @return The board API
 */
const hal_board_api_t *hal_board_get(void);

/**
 * @brief Initialize the board (LCD, Touch, Backlight, etc.)
 * 
 * @return esp_err_t ESP_OK on success
 */
esp_err_t board_init_impl(void);

/**
 * @brief Get the LVGL display handle
 * 
 * @return lv_display_t* 
 */
lv_display_t *board_get_display(void);

/**
 * @brief Set the LCD brightness
 * 
 * @param brightness_percent 0-100
 * @return esp_err_t 
 */
esp_err_t board_lcd_brightness_set(int brightness_percent);

/**
 * @brief Rotate the display
 * 
 * @param dir rotation direction
 * @return esp_err_t 
 */
esp_err_t board_lcd_rotate(lv_display_rotation_t dir);
