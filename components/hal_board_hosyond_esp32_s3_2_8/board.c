#include <stdio.h>
#include <freertos/FreeRTOS.h>
#include <esp_log.h>
#include <esp_err.h>
#include <esp_check.h>
#include <driver/gpio.h>
#include <driver/ledc.h>
// #include <driver/i2c.h>
#include "driver/i2c_master.h"
#include <driver/spi_master.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_touch.h>
// #include <esp_lcd_touch_ft6x36.h>
#include "esp_lcd_touch_ft5x06.h"

#include "include/hardware.h"

#include <esp_lcd_ili9341.h>

#include <lvgl.h>
#include <esp_lvgl_port.h>

#include "board_api.h"
#include "board.h"

static const char *TAG = "hal_board_hosyond_esp32_s3_2_8";

static lv_display_t *lvgl_display = NULL;

static esp_err_t display_init_impl(void);
static lv_disp_t *display_lvgl_register_impl(void);
static esp_err_t touch_init_impl(void);
static esp_err_t touch_lvgl_register_impl(lv_disp_t *disp);

static bool i2c_initialized = false;
static bool spi_initialized = false;
static i2c_master_bus_handle_t i2c_handle = NULL;

static const hal_board_api_t API = {
    .board_init = board_init_impl,
    .display_init = display_init_impl,
    .display_lvgl_register = display_lvgl_register_impl,
    .touch_init = touch_init_impl,
    .touch_lvgl_register = touch_lvgl_register_impl,
    .lcd_brightness_set = board_lcd_brightness_set,
    .lcd_rotate = board_lcd_rotate,
};

esp_err_t bsp_i2c_init(void)
{
    /* I2C was initialized before */
    if (i2c_initialized) {
        return ESP_OK;
    }

    i2c_master_bus_config_t i2c_bus_conf = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .sda_io_num = TOUCH_SDA,
        .scl_io_num = TOUCH_SCL,
        .i2c_port = TOUCH_I2C_PORT,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_conf, &i2c_handle));
    vTaskDelay(pdMS_TO_TICKS(20));

    i2c_initialized = true;

    return ESP_OK;
}

i2c_master_bus_handle_t bsp_i2c_get_handle(void)
{
    return i2c_handle;
}

static esp_err_t bsp_spi_init()
{
    /* SPI was initialized before */
    if (spi_initialized) {
        return ESP_OK;
    }

    ESP_LOGD(TAG, "Initialize SPI bus");

    const spi_bus_config_t buscfg = {
        .mosi_io_num = LCD_SPI_MOSI,
        .miso_io_num = LCD_SPI_MISO,
        .sclk_io_num = LCD_SPI_CLK,
        .quadwp_io_num = GPIO_NUM_NC,
        .quadhd_io_num = GPIO_NUM_NC,
        // .max_transfer_sz = LCD_DRAWBUF_SIZE * sizeof(uint16_t),
        .max_transfer_sz = 4000,
    };

    ESP_RETURN_ON_ERROR(spi_bus_initialize(LCD_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO), TAG, "SPI init failed");

    spi_initialized = true;

    return ESP_OK;
}

const hal_board_api_t *hal_board_get(void) {
    return &API;
}

static esp_err_t lcd_brightness_init(void) {
    const ledc_channel_config_t LCD_backlight_channel = {
        .gpio_num = LCD_BACKLIGHT,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LCD_BACKLIGHT_LEDC_CH,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = 1,
        .duty = 0,
        .hpoint = 0,
        .flags.output_invert = false
    };

    const ledc_timer_config_t LCD_backlight_timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = 1,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK
    };

    ESP_ERROR_CHECK(ledc_timer_config(&LCD_backlight_timer));
    ESP_ERROR_CHECK(ledc_channel_config(&LCD_backlight_channel));

    return ESP_OK;
}

esp_err_t board_lcd_brightness_set(int brightness_percent) {
    if (brightness_percent > 100) {
        brightness_percent = 100;
    }
    if (brightness_percent < 0) {
        brightness_percent = 0;
    }

    ESP_LOGI(TAG, "Setting LCD backlight: %d%%", brightness_percent);

    uint32_t duty_cycle = (1023 * brightness_percent) / 100;

    ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, LCD_BACKLIGHT_LEDC_CH, duty_cycle));
    ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, LCD_BACKLIGHT_LEDC_CH));

    return ESP_OK;
}

esp_err_t board_lcd_rotate(lv_display_rotation_t dir) {
    if (lvgl_display) {
        lv_display_set_rotation(lvgl_display, dir);
        return ESP_OK;
    }
    return ESP_FAIL;
}

static esp_err_t lcd_init(esp_lcd_panel_io_handle_t *lcd_io, esp_lcd_panel_handle_t *lcd_panel) {
    /* Initialize SPI */
    ESP_RETURN_ON_ERROR(bsp_spi_init(), TAG, "SPI init failed");

    ESP_LOGI(TAG, "Install panel IO");
    const esp_lcd_panel_io_spi_config_t io_config = {
        .cs_gpio_num = LCD_CS,
        .dc_gpio_num = LCD_DC,
        .spi_mode = 0,
        .pclk_hz = LCD_PIXEL_CLOCK_HZ,
        .trans_queue_depth = 10,
        .lcd_cmd_bits = LCD_CMD_BITS,
        .lcd_param_bits = LCD_PARAM_BITS,
    };

    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_SPI_HOST, &io_config, lcd_io), TAG,
                        "LCD new panel io failed");

    ESP_LOGI(TAG, "Install LCD driver");
    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = LCD_RESET,
        /* ESP-IDF 6 removed the deprecated color_space field; rgb_ele_order
         * has been its replacement since 5.x. */
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .bits_per_pixel = LCD_BITS_PIXEL,
    };

    esp_err_t r = esp_lcd_new_panel_ili9341(*lcd_io, &panel_config, lcd_panel);

    esp_lcd_panel_reset(*lcd_panel);
    esp_lcd_panel_init(*lcd_panel);

    esp_lcd_panel_invert_color(*lcd_panel, LCD_INVERT_COLORS);

    esp_lcd_panel_mirror(*lcd_panel, LCD_MIRROR_X, LCD_MIRROR_Y);
    // TODO Check if disp_on_off is necessary
    esp_lcd_panel_disp_on_off(*lcd_panel, true);

    return r;
}

static lv_display_t *lvgl_init(esp_lcd_panel_io_handle_t lcd_io, esp_lcd_panel_handle_t lcd_panel) {
    const lvgl_port_cfg_t lvgl_cfg = {
        .task_priority = 4,
        .task_stack = 8192,
        .task_affinity = -1,
        .task_max_sleep_ms = 500,
        .timer_period_ms = 5
    };

    esp_err_t e = lvgl_port_init(&lvgl_cfg);
    if (e != ESP_OK) {
        ESP_LOGI(TAG, "lvgl_port_init() failed: %s", esp_err_to_name(e));
        return NULL;
    }

    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = lcd_io,
        .panel_handle = lcd_panel,
        .buffer_size = LCD_DRAWBUF_SIZE,
        .double_buffer = LCD_DOUBLE_BUFFER,
        .hres = LCD_H_RES,
        .vres = LCD_V_RES,
        .monochrome = false,
        .rotation = {
            .swap_xy = false,
            .mirror_x = LCD_MIRROR_X,
            .mirror_y = LCD_MIRROR_Y,
        },
        .flags = {
            .buff_dma = true,
            .buff_spiram = false,
            .swap_bytes = true,
        }
    };

    return lvgl_port_add_disp(&disp_cfg);
}

static uint16_t map(uint16_t n, uint16_t in_min, uint16_t in_max, uint16_t out_min, uint16_t out_max) {
    uint16_t value = (n - in_min) * (out_max - out_min) / (in_max - in_min);
    return (value < out_min) ? out_min : ((value > out_max) ? out_max : value);
}

static void process_coordinates(esp_lcd_touch_handle_t tp, uint16_t *x, uint16_t *y, uint16_t *strength,
                                uint8_t *point_num, uint8_t max_point_num) {
    *x = map(*x, TOUCH_X_RES_MIN, TOUCH_X_RES_MAX, 0, LCD_H_RES);
    *y = map(*y, TOUCH_Y_RES_MIN, TOUCH_Y_RES_MAX, 0, LCD_V_RES);
}

static esp_err_t touch_init(esp_lcd_touch_handle_t *tp) {
    /* Initilize I2C */
    ESP_RETURN_ON_ERROR(bsp_i2c_init(), TAG, "I2C init failed");

    esp_lcd_panel_io_handle_t io_handle = NULL;

    esp_lcd_touch_config_t tp_cfg = {
        .x_max = LCD_H_RES,
        .y_max = LCD_V_RES,
        .rst_gpio_num = TOUCH_RST,
        .int_gpio_num = TOUCH_IRQ,
        .levels = {.reset = 0, .interrupt = 0},
        .flags =
        {
            .swap_xy = TOUCH_SWAP_XY,
            .mirror_x = TOUCH_MIRROR_X,
            .mirror_y = TOUCH_MIRROR_Y
        },
        .process_coordinates = process_coordinates,
        .interrupt_callback = NULL
    };

    esp_lcd_panel_io_i2c_config_t tp_io_config = ESP_LCD_TOUCH_IO_I2C_FT5x06_CONFIG();
    tp_io_config.scl_speed_hz = TOUCH_CLOCK_HZ;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(i2c_handle, &tp_io_config, &io_handle), TAG, "Touch new panel io failed");

    esp_err_t touch_err = esp_lcd_touch_new_i2c_ft5x06(io_handle, &tp_cfg, tp);
    if (touch_err != ESP_OK) {
        ESP_LOGE(TAG, "FT6x36 init failed: %s", esp_err_to_name(touch_err));
        return touch_err;
    }

    return ESP_OK;
}

static esp_lcd_panel_io_handle_t lcd_io_h = NULL;
static esp_lcd_panel_handle_t lcd_panel_h = NULL;
static esp_lcd_touch_handle_t tp_h = NULL;

static esp_err_t display_init_impl(void) {
    return lcd_init(&lcd_io_h, &lcd_panel_h);
}

static lv_disp_t *display_lvgl_register_impl(void) {
    lvgl_display = lvgl_init(lcd_io_h, lcd_panel_h);
    return lvgl_display;
}

static esp_err_t touch_init_impl(void) {
    return touch_init(&tp_h);
}

static esp_err_t touch_lvgl_register_impl(lv_disp_t *disp) {
    lvgl_port_touch_cfg_t touch_cfg = {
        .disp = disp,
        .handle = tp_h,
    };
    return (lvgl_port_add_touch(&touch_cfg) != NULL) ? ESP_OK : ESP_FAIL;
}

esp_err_t board_init_impl(void) {
    return lcd_brightness_init();
}

lv_display_t *board_get_display(void) {
    return lvgl_display;
}
