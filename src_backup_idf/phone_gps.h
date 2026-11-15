#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    double   lat;
    double   lon;
    double   speed_mps;
    double   heading_deg;
    float    accuracy_m;
    bool     valid;
    uint32_t last_update_ms;
    bool     has_guidance;
    int      turn_dist_m;
    int      turn_angle;
    char     cur_road[64];
    char     next_road[64];
} phone_gps_fix_t;

typedef struct {
    char     dest_name[64];
    double   dest_lat;
    double   dest_lon;
    double  *lats;
    double  *lons;
    int      point_count;
    double  *tl_lats;
    double  *tl_lons;
    int      tl_count;
} phone_route_t;

typedef void (*phone_gps_cb_t)(const phone_gps_fix_t *fix);
typedef void (*phone_route_cb_t)(const phone_route_t *route);

/**
 * @brief Initialize and start dual-mode Wi-Fi (AP + STA) and web server for companion & GPS/route streaming.
 * @param gps_cb Callback invoked when a new GPS fix arrives.
 * @param route_cb Callback invoked when a new route arrives.
 */
bool phone_gps_start(phone_gps_cb_t gps_cb, phone_route_cb_t route_cb);

/**
 * @brief Get the latest received GPS fix.
 */
void phone_gps_get_latest(phone_gps_fix_t *out_fix);

/**
 * @brief Check if phone is currently connected and actively streaming GPS.
 */
bool phone_gps_is_active(void);

/**
 * @brief Check if watch is connected to home Wi-Fi and has internet.
 */
bool phone_gps_is_wifi_connected(void);

#ifdef __cplusplus
}
#endif

