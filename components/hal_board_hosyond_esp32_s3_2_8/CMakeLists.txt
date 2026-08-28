if(IDF_TARGET STREQUAL "esp32s3")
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
    )
endif ()
