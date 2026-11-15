#pragma once

#include "lvgl.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize the offline Hangzhou map display and UI controls.
 * @param parent_screen Root LVGL screen (usually lv_screen_active())
 * @return true on success, false otherwise
 */
bool map_manager_init(lv_obj_t* parent_screen);

/**
 * @brief Update the GPS marker position and heading from phone fix.
 */
void map_manager_update_gps(double lat, double lon, double heading_deg, float accuracy_m);

/**
 * @brief Set or update the active route to display on the map.
 */
void map_manager_set_route(const double *lats, const double *lons, int point_count, const char *dest_name);

/**
 * @brief Set intersection traffic light markers along the active route.
 */
void map_manager_set_traffic_lights(const double *lats, const double *lons, int count);

/**
 * @brief Clear active route from map.
 */
void map_manager_clear_route(void);

/**
 * @brief Scroll view to center on current phone GPS position (or Hangzhou center).
 */
void map_manager_center_on_gps(void);

/**
 * @brief Update the status text in the top status bar.
 */
void map_manager_set_status_text(const char* text);

/**
 * @brief Update the turn-by-turn navigation widget (top card).
 * @param turn_angle Angle in degrees (<0 left, >0 right, ~0 straight)
 * @param dist_m Distance in meters to the turn/action
 * @param road Current road name or action prefix
 * @param next_road Next road name to enter
 */
void map_manager_update_guidance(int turn_angle, int dist_m, const char *road, const char *next_road);

/**
 * @brief Zoom in by one level (max 18).
 */
void map_manager_zoom_in(void);

/**
 * @brief Zoom out by one level (min 14).
 */
void map_manager_zoom_out(void);

/**
 * @brief Get current active zoom level.
 */
int map_manager_get_zoom(void);

#ifdef __cplusplus
}
#endif
