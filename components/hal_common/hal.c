#include "hal_common/hal.h"

#include <esp_err.h>
#include <esp_log.h>

#include "board_api.h"

static const hal_board_api_t *current_board = NULL;

static const char *TAG = "hal_common HAL";

void hal_board_register(const hal_board_api_t *api) {
    current_board = api;
}

esp_err_t hal_board_init(void)
{
    // Register the current board
    hal_board_register(hal_board_get());

    // Get the current board
    if (current_board == NULL) {
        ESP_LOGE(TAG, "No board API found!");
        return ESP_ERR_INVALID_STATE;
    }
    if (current_board->board_init == NULL) {
        ESP_LOGE(TAG, "Board API no board_init!");
        return ESP_ERR_INVALID_STATE;
    }

    // Return the init function
    return current_board->board_init();
}

esp_err_t hal_lcd_brightness_set(int brightness_percent)
{
    const hal_board_api_t *b = hal_board_get();
    if (!b || !b->lcd_brightness_set) return ESP_ERR_INVALID_STATE;
    return b->lcd_brightness_set(brightness_percent);
}

esp_err_t hal_lcd_rotate(lv_display_rotation_t dir)
{
    const hal_board_api_t *b = hal_board_get();
    if (!b || !b->lcd_rotate) return ESP_ERR_INVALID_STATE;
    return b->lcd_rotate(dir);
}
