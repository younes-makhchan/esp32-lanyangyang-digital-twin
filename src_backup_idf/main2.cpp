#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "map_manager.h"
#include "phone_gps.h"

static const char *TAG = "MAIN";

static void on_phone_gps_fix(const phone_gps_fix_t *fix)
{
    if (fix && fix->valid) {
        bsp_display_lock(0);
        map_manager_update_gps(fix->lat, fix->lon, fix->heading_deg, fix->accuracy_m);
        if (fix->has_guidance) {
            map_manager_update_guidance(fix->turn_angle, fix->turn_dist_m, fix->cur_road, fix->next_road);
        }
        bsp_display_unlock();
    }
}

static void on_phone_route(const phone_route_t *route)
{
    if (route && route->point_count >= 2) {
        bsp_display_lock(0);
        map_manager_set_route(route->lats, route->lons, route->point_count, route->dest_name);
        if (route->tl_lats && route->tl_lons && route->tl_count > 0) {
            map_manager_set_traffic_lights(route->tl_lats, route->tl_lons, route->tl_count);
        }
        bsp_display_unlock();
    }
}

extern "C" void app_main(void)
{
    ESP_LOGI(TAG, "Starting Hangzhou Offline Map System on ESP32-S3-Touch-AMOLED-2.06...");

    // 1. Initialize NVS (needed for Wi-Fi storage)
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    // 2. Initialize display and LVGL port
    lv_display_t *disp = bsp_display_start();
    if (!disp) {
        ESP_LOGE(TAG, "Failed to start display!");
        return;
    }
    bsp_display_brightness_init();
    bsp_display_brightness_set(100);
    bsp_display_backlight_on();

    // 3. Optional microSD card mount (skipped cleanly if no card is inserted)
    ESP_LOGI(TAG, "Checking for SD card...");
    esp_err_t sd_ret = bsp_sdcard_mount();
    if (sd_ret != ESP_OK) {
        ESP_LOGI(TAG, "No SD card inserted (%s) - running in pure PSRAM tile cache mode", esp_err_to_name(sd_ret));
    } else {
        ESP_LOGI(TAG, "SD card mounted successfully at /sdcard!");
    }

    // 4. Start Phone GPS streaming server (Wi-Fi Dual Mode: SoftAP + STA + Web Server)
    ESP_LOGI(TAG, "Starting Wi-Fi Dual Mode and AMap web companion...");
    phone_gps_start(on_phone_gps_fix, on_phone_route);

    // 5. Initialize Map UI on active screen
    bsp_display_lock(0);
    lv_obj_t *scr = lv_screen_active();
    bool map_ok = map_manager_init(scr);
    if (!map_ok) {
        ESP_LOGE(TAG, "Map manager initialization failed!");
    }
    bsp_display_unlock();

    ESP_LOGI(TAG, "Hangzhou AMap Navigation running! Connect phone to ESP32-Hangzhou-Map and visit http://192.168.4.1");

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
