if(IDF_TARGET STREQUAL "esp32")
    idf_component_register(
            SRCS
              "board.c"
            INCLUDE_DIRS
              "include"
            REQUIRES
              esp_lcd
              esp_lvgl_port
              lvgl
              # ESP-IDF 6 finished splitting the monolithic `driver`
              # component; name the pieces this board actually uses.
              esp_driver_gpio
              esp_driver_ledc
              esp_driver_spi
              esp_driver_i2c
              hal_api
            PRIV_REQUIRES
              esp_lcd_ili9341
              esp_lcd_touch_xpt2046
    )
endif()
