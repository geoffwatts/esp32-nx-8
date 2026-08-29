idf_component_register(
        SRCS
          "ha_mqtt.c"
        INCLUDE_DIRS
          "include"
        REQUIRES
          mqtt
          # cJSON left the IDF core tree in 6.0; the registry component
          # registers itself as `cjson`, not `json`.
          cjson
          nx8_panel
          storage
          diag
          wifi
          esp_timer
          ota
          esp_app_format
          esp_hw_support
)
