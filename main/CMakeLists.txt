FILE(GLOB_RECURSE app_sources ${CMAKE_SOURCE_DIR}/main/*.c)

idf_component_register(
        SRCS
          ${app_sources}
        INCLUDE_DIRS
          "."
        REQUIRES
          hal_common
          ${BOARD_HAL}
          esp_lvgl_port
          lvgl
          storage
          nvs_flash
          ui
          wifi
          nx8_panel
          ha_mqtt
          diag
          evlog
          ota
          netcli
          timesync
          app_update
          espcoredump
)
