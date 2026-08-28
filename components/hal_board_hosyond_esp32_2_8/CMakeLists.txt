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
              driver
              hal_api
            PRIV_REQUIRES
              esp_lcd_ili9341
              esp_lcd_touch_xpt2046
    )
endif()
