if(NOT DEFINED BOARD_HAL OR "${BOARD_HAL}" STREQUAL "")
    if(IDF_TARGET STREQUAL "esp32s3")
        set(BOARD_HAL "hal_board_hosyond_esp32_s3_2_8")
    elseif(IDF_TARGET STREQUAL "esp32")
        set(BOARD_HAL "hal_board_hosyond_esp32_2_8")
    else()
        message(FATAL_ERROR "Unsupported IDF_TARGET='${IDF_TARGET}' and BOARD_HAL not set")
    endif()
endif()

message(STATUS "hal_common: using BOARD_HAL='${BOARD_HAL}' (IDF_TARGET='${IDF_TARGET}')")

idf_component_register(
        SRCS
          "hal.c"
          "display.c"
          "touch.c"
        INCLUDE_DIRS
          "include"
        REQUIRES
          lvgl
          esp_lcd
          hal_api
)
