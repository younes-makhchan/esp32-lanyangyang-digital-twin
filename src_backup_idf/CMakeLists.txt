idf_component_register(
    SRCS "main.cpp" "phone_gps.cpp" "map_manager.cpp" "font_chinese_16.c" "font_chinese_20.c"
    INCLUDE_DIRS "."
    REQUIRES esp32_s3_touch_amoled_2_06 map_tiles lvgl esp_wifi esp_http_server esp_http_client esp_event nvs_flash json esp_timer
)
