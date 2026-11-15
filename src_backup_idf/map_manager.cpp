#include "map_manager.h"
#include "map_view.h"
#include "map_tile_cache.h"
#include "map_geo.h"
#include "map_route.h"
#include "esp_log.h"
#include "esp_timer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

extern const lv_font_t font_chinese_16;
extern const lv_font_t font_chinese_20;

static const char *TAG = "MAP_MGR";

// Screen resolution
#define SCREEN_WIDTH  410
#define SCREEN_HEIGHT 502

#define MIN_ZOOM 11
#define MAX_ZOOM 18
#define HZ_DEFAULT_ZOOM 16

// Default Hangzhou center (West Lake / Downtown)
#define HZ_DEFAULT_LAT 30.250000
#define HZ_DEFAULT_LON 120.150000

// SD card tile path & pure PSRAM cache capacity
#define SDCARD_MOUNT  "/sdcard"
#define TILE_FOLDER   "amap_cache"
#define CACHE_CAPACITY 48

static lv_obj_t *s_map_view = NULL;
static map_route_handle_t s_active_route = NULL;

// Overlay UI objects on lv_layer_top()
static lv_obj_t *s_status_card = NULL;
static lv_obj_t *s_turn_icon_canvas = NULL;
static lv_draw_buf_t *s_turn_canvas_draw_buf = NULL;
static lv_obj_t *s_nav_road_lbl = NULL;
static lv_obj_t *s_nav_dist_lbl = NULL;

typedef enum {
    NAV_ARROW_STRAIGHT = 0,
    NAV_ARROW_LEFT,
    NAV_ARROW_RIGHT,
    NAV_ARROW_UTURN
} nav_arrow_type_t;

static nav_arrow_type_t s_current_arrow = NAV_ARROW_STRAIGHT;

#define ARROW_CANVAS_W 40
#define ARROW_CANVAS_H 48

static void render_nav_arrow(nav_arrow_type_t arrow_type)
{
    if (!s_turn_icon_canvas) return;

    lv_layer_t layer;
    lv_canvas_init_layer(s_turn_icon_canvas, &layer);

    // Clear background to fully transparent
    lv_canvas_fill_bg(s_turn_icon_canvas, lv_color_hex(0x000000), LV_OPA_TRANSP);

    lv_draw_rect_dsc_t rect_dsc;
    lv_draw_rect_dsc_init(&rect_dsc);
    rect_dsc.bg_color = lv_color_hex(0xFFFFFF);
    rect_dsc.bg_opa = LV_OPA_COVER;
    rect_dsc.border_width = 0;

    lv_draw_triangle_dsc_t tri_dsc;
    lv_draw_triangle_dsc_init(&tri_dsc);
    tri_dsc.color = lv_color_hex(0xFFFFFF);
    tri_dsc.opa = LV_OPA_COVER;

    lv_area_t r_coords;

    if (arrow_type == NAV_ARROW_STRAIGHT) {
        // Vertical stem: width 11px, from y=18 to y=45, x center = 20 (x: 15 to 25)
        r_coords.x1 = 15;
        r_coords.y1 = 17;
        r_coords.x2 = 25;
        r_coords.y2 = 45;
        rect_dsc.radius = 2;
        lv_draw_rect(&layer, &rect_dsc, &r_coords);

        // Triangular arrowhead pointing UP
        // Top tip at (20, 3)
        // Bottom-left at (6, 21), Bottom-right at (34, 21)
        tri_dsc.p[0].x = 20; tri_dsc.p[0].y = 3;
        tri_dsc.p[1].x = 6;  tri_dsc.p[1].y = 21;
        tri_dsc.p[2].x = 34; tri_dsc.p[2].y = 21;
        lv_draw_triangle(&layer, &tri_dsc);
    }
    else if (arrow_type == NAV_ARROW_LEFT) {
        // Left Turn:
        // Vertical bar rising on right side (x: 23 to 33, y: 17 to 45)
        r_coords.x1 = 23;
        r_coords.y1 = 17;
        r_coords.x2 = 33;
        r_coords.y2 = 45;
        rect_dsc.radius = 2;
        lv_draw_rect(&layer, &rect_dsc, &r_coords);

        // Horizontal bar going left from corner (x: 16 to 33, y: 14 to 24)
        r_coords.x1 = 16;
        r_coords.y1 = 14;
        r_coords.x2 = 33;
        r_coords.y2 = 24;
        rect_dsc.radius = 4; // curved outer corner
        lv_draw_rect(&layer, &rect_dsc, &r_coords);

        // Triangular arrowhead pointing LEFT
        // Tip at (3, 19)
        // Top-right at (20, 6), Bottom-right at (20, 32)
        tri_dsc.p[0].x = 3;  tri_dsc.p[0].y = 19;
        tri_dsc.p[1].x = 20; tri_dsc.p[1].y = 6;
        tri_dsc.p[2].x = 20; tri_dsc.p[2].y = 32;
        lv_draw_triangle(&layer, &tri_dsc);
    }
    else if (arrow_type == NAV_ARROW_RIGHT) {
        // Right Turn:
        // Vertical bar rising on left side (x: 7 to 17, y: 17 to 45)
        r_coords.x1 = 7;
        r_coords.y1 = 17;
        r_coords.x2 = 17;
        r_coords.y2 = 45;
        rect_dsc.radius = 2;
        lv_draw_rect(&layer, &rect_dsc, &r_coords);

        // Horizontal bar going right from corner (x: 7 to 24, y: 14 to 24)
        r_coords.x1 = 7;
        r_coords.y1 = 14;
        r_coords.x2 = 24;
        r_coords.y2 = 24;
        rect_dsc.radius = 4; // curved outer corner
        lv_draw_rect(&layer, &rect_dsc, &r_coords);

        // Triangular arrowhead pointing RIGHT
        // Tip at (37, 19)
        // Top-left at (20, 6), Bottom-left at (20, 32)
        tri_dsc.p[0].x = 37; tri_dsc.p[0].y = 19;
        tri_dsc.p[1].x = 20; tri_dsc.p[1].y = 6;
        tri_dsc.p[2].x = 20; tri_dsc.p[2].y = 32;
        lv_draw_triangle(&layer, &tri_dsc);
    }
    else if (arrow_type == NAV_ARROW_UTURN) {
        // U-Turn (left curving back down)
        r_coords.x1 = 23; r_coords.y1 = 16; r_coords.x2 = 33; r_coords.y2 = 45;
        rect_dsc.radius = 2;
        lv_draw_rect(&layer, &rect_dsc, &r_coords);

        r_coords.x1 = 12; r_coords.y1 = 6; r_coords.x2 = 33; r_coords.y2 = 16;
        rect_dsc.radius = 4;
        lv_draw_rect(&layer, &rect_dsc, &r_coords);

        r_coords.x1 = 12; r_coords.y1 = 16; r_coords.x2 = 22; r_coords.y2 = 28;
        rect_dsc.radius = 2;
        lv_draw_rect(&layer, &rect_dsc, &r_coords);

        // Arrowhead pointing down at (17, 43)
        tri_dsc.p[0].x = 17; tri_dsc.p[0].y = 43;
        tri_dsc.p[1].x = 5;  tri_dsc.p[1].y = 26;
        tri_dsc.p[2].x = 29; tri_dsc.p[2].y = 26;
        lv_draw_triangle(&layer, &tri_dsc);
    }

    lv_canvas_finish_layer(s_turn_icon_canvas, &layer);
    lv_obj_invalidate(s_turn_icon_canvas);
}

static lv_obj_t *s_zoom_bar = NULL;
static lv_obj_t *s_zoom_in_btn = NULL;
static lv_obj_t *s_zoom_out_btn = NULL;
static lv_obj_t *s_zoom_lbl = NULL;
static lv_obj_t *s_center_btn = NULL;

static int s_current_zoom = HZ_DEFAULT_ZOOM;
static double s_current_lat = HZ_DEFAULT_LAT;
static double s_current_lon = HZ_DEFAULT_LON;
static double s_current_heading = 0.0;
static bool s_has_gps_fix = false;

// Debounce timestamp (ms)
static int64_t s_last_zoom_action_ms = 0;

static void update_zoom_ui(void)
{
    if (s_map_view) {
        s_current_zoom = map_view_get_zoom(s_map_view);
    }
    if (s_zoom_lbl) {
        char buf[16];
        snprintf(buf, sizeof(buf), "Z%d", s_current_zoom);
        lv_label_set_text(s_zoom_lbl, buf);
    }
}

void map_manager_zoom_in(void)
{
    if (!s_map_view) return;
    int cur = map_view_get_zoom(s_map_view);
    if (cur < MAX_ZOOM) {
        map_view_zoom_in(s_map_view);
        s_current_zoom = map_view_get_zoom(s_map_view);
        ESP_LOGI(TAG, "Zoomed IN to Z%d", s_current_zoom);
        update_zoom_ui();
    } else {
        ESP_LOGI(TAG, "Already at MAX_ZOOM (%d)", MAX_ZOOM);
    }
}

void map_manager_zoom_out(void)
{
    if (!s_map_view) return;
    int cur = map_view_get_zoom(s_map_view);
    if (cur > MIN_ZOOM) {
        map_view_zoom_out(s_map_view);
        s_current_zoom = map_view_get_zoom(s_map_view);
        ESP_LOGI(TAG, "Zoomed OUT to Z%d", s_current_zoom);
        update_zoom_ui();
    } else {
        ESP_LOGI(TAG, "Already at MIN_ZOOM (%d)", MIN_ZOOM);
    }
}

int map_manager_get_zoom(void)
{
    if (s_map_view) {
        return map_view_get_zoom(s_map_view);
    }
    return s_current_zoom;
}

void map_manager_center_on_gps(void)
{
    if (!s_map_view) return;

    if (s_has_gps_fix) {
        ESP_LOGI(TAG, "Centering map on GPS fix: (%.6f, %.6f)", s_current_lat, s_current_lon);
        map_view_set_center(s_map_view, s_current_lat, s_current_lon);
        map_view_set_follow(s_map_view, true);
    } else {
        ESP_LOGI(TAG, "Centering map on default Hangzhou center: (%.6f, %.6f)", HZ_DEFAULT_LAT, HZ_DEFAULT_LON);
        map_view_set_center(s_map_view, HZ_DEFAULT_LAT, HZ_DEFAULT_LON);
    }
}

static void zoom_in_btn_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_CLICKED || code == LV_EVENT_SHORT_CLICKED || code == LV_EVENT_PRESSED) {
        int64_t now = esp_timer_get_time() / 1000;
        if (now - s_last_zoom_action_ms > 200) {
            s_last_zoom_action_ms = now;
            map_manager_zoom_in();
        }
    }
}

static void zoom_out_btn_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_CLICKED || code == LV_EVENT_SHORT_CLICKED || code == LV_EVENT_PRESSED) {
        int64_t now = esp_timer_get_time() / 1000;
        if (now - s_last_zoom_action_ms > 200) {
            s_last_zoom_action_ms = now;
            map_manager_zoom_out();
        }
    }
}

static void center_btn_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_CLICKED || code == LV_EVENT_SHORT_CLICKED || code == LV_EVENT_PRESSED) {
        int64_t now = esp_timer_get_time() / 1000;
        if (now - s_last_zoom_action_ms > 200) {
            s_last_zoom_action_ms = now;
            map_manager_center_on_gps();
        }
    }
}

void map_manager_update_gps(double lat, double lon, double heading_deg, float accuracy_m)
{
    s_current_lat = lat;
    s_current_lon = lon;
    s_current_heading = heading_deg;
    bool first_fix = !s_has_gps_fix;
    s_has_gps_fix = true;

    if (s_map_view) {
        map_view_set_position(s_map_view, lat, lon, s_current_heading, true);
        if (first_fix) {
            map_view_set_center(s_map_view, lat, lon);
            map_view_set_follow(s_map_view, true);
        }
    }
}

void map_manager_update_guidance(int turn_angle, int dist_m, const char *road, const char *next_road)
{
    if (!s_status_card || !s_nav_road_lbl || !s_nav_dist_lbl) return;

    nav_arrow_type_t arrow = NAV_ARROW_STRAIGHT;
    char dist_buf[64];
    char road_buf[96];

    if (dist_m <= 15) {
        arrow = NAV_ARROW_STRAIGHT;
        snprintf(road_buf, sizeof(road_buf), "到达目的地");
        snprintf(dist_buf, sizeof(dist_buf), "已到达");
    } else if (dist_m < 350 && (turn_angle < -25 || turn_angle > 25)) {
        if (turn_angle <= -135 || turn_angle >= 135) {
            arrow = NAV_ARROW_UTURN;
            snprintf(road_buf, sizeof(road_buf), "前方 掉头");
            snprintf(dist_buf, sizeof(dist_buf), "%d米后 掉头", dist_m);
        } else if (turn_angle < -25) {
            arrow = NAV_ARROW_LEFT;
            if (next_road && next_road[0]) {
                snprintf(road_buf, sizeof(road_buf), "进入 %s", next_road);
            } else {
                snprintf(road_buf, sizeof(road_buf), "前方 左转");
            }
            snprintf(dist_buf, sizeof(dist_buf), "%d米后 左转", dist_m);
        } else {
            arrow = NAV_ARROW_RIGHT;
            if (next_road && next_road[0]) {
                snprintf(road_buf, sizeof(road_buf), "进入 %s", next_road);
            } else {
                snprintf(road_buf, sizeof(road_buf), "前方 右转");
            }
            snprintf(dist_buf, sizeof(dist_buf), "%d米后 右转", dist_m);
        }
    } else {
        arrow = NAV_ARROW_STRAIGHT;
        if (road && road[0]) {
            snprintf(road_buf, sizeof(road_buf), "沿 %s 骑行", road);
        } else {
            snprintf(road_buf, sizeof(road_buf), "当前道路");
        }
        if (dist_m >= 1000) {
            snprintf(dist_buf, sizeof(dist_buf), "直行 %.1f公里", dist_m / 1000.0);
        } else {
            snprintf(dist_buf, sizeof(dist_buf), "直行 %d米", dist_m);
        }
    }

    if (s_current_arrow != arrow) {
        s_current_arrow = arrow;
        render_nav_arrow(arrow);
    }
    lv_label_set_text(s_nav_road_lbl, road_buf);
    lv_label_set_text(s_nav_dist_lbl, dist_buf);
}

void map_manager_set_route(const double *lats, const double *lons, int point_count, const char *dest_name)
{
    if (!s_map_view) return;

    if (s_active_route) {
        map_route_free(s_active_route);
        s_active_route = NULL;
    }

    if (lats && lons && point_count >= 2) {
        s_active_route = map_route_create_from_points(lats, lons, point_count, true);
        if (s_active_route) {
            map_view_set_route(s_map_view, s_active_route);
            map_view_set_follow(s_map_view, true);
            ESP_LOGI(TAG, "Active route attached to map_view with %d waypoints", point_count);

            uint32_t total_m = map_route_get_total_distance_m(s_active_route);
            char road_buf[96];
            snprintf(road_buf, sizeof(road_buf), "目的地: %s", dest_name ? dest_name : "终点");
            char dist_buf[48];
            if (total_m >= 1000) {
                snprintf(dist_buf, sizeof(dist_buf), "全程 %.1f公里", total_m / 1000.0);
            } else {
                snprintf(dist_buf, sizeof(dist_buf), "全程 %u米", (unsigned)total_m);
            }

            if (s_current_arrow != NAV_ARROW_STRAIGHT) {
                s_current_arrow = NAV_ARROW_STRAIGHT;
                render_nav_arrow(s_current_arrow);
            }
            if (s_nav_road_lbl) lv_label_set_text(s_nav_road_lbl, road_buf);
            if (s_nav_dist_lbl) lv_label_set_text(s_nav_dist_lbl, dist_buf);
        }
    } else {
        map_view_set_route(s_map_view, NULL);
        map_view_set_traffic_lights(s_map_view, NULL, NULL, 0);
    }
}

void map_manager_set_traffic_lights(const double *lats, const double *lons, int count)
{
    if (!s_map_view) return;
    map_view_set_traffic_lights(s_map_view, lats, lons, count);
}

void map_manager_clear_route(void)
{
    if (s_active_route) {
        map_route_free(s_active_route);
        s_active_route = NULL;
    }
    if (s_map_view) {
        map_view_set_route(s_map_view, NULL);
        map_view_set_traffic_lights(s_map_view, NULL, NULL, 0);
    }
}

void map_manager_set_status_text(const char *text)
{
    if (s_nav_road_lbl && text) {
        lv_label_set_text(s_nav_road_lbl, text);
    }
}

static void screen_touch_debug_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        lv_indev_t *indev = lv_indev_active();
        if (indev) {
            lv_point_t p;
            lv_indev_get_point(indev, &p);
            ESP_LOGI(TAG, "Touch PRESSED at (%d, %d)", (int)p.x, (int)p.y);
        }
    }
}

bool map_manager_init(lv_obj_t *parent_screen)
{
    ESP_LOGI(TAG, "Initializing continuous map_view engine for Hangzhou (Z14-Z18, 36 cache slots)...");

    // 1. Create native continuous map widget
    s_map_view = map_view_create(parent_screen);
    if (!s_map_view) {
        ESP_LOGE(TAG, "Failed to create map_view widget!");
        return false;
    }
    lv_obj_set_size(s_map_view, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_align(s_map_view, LV_ALIGN_TOP_LEFT, 0, 0);

    // 2. Attach SD card tile source with 36-tile LRU cache (enables 1-ring prefetching)
    bool tile_source_ok = map_view_set_tile_source(s_map_view, SDCARD_MOUNT, TILE_FOLDER, CACHE_CAPACITY, true);
    if (!tile_source_ok) {
        ESP_LOGW(TAG, "Tile source /sdcard/tiles not ready (check SD card mount)");
    } else {
        ESP_LOGI(TAG, "Tile source /sdcard/tiles mounted to map_view with %d slots", CACHE_CAPACITY);
    }

    // Zoom Range: 11 to 18
    map_view_set_zoom_range(s_map_view, MIN_ZOOM, MAX_ZOOM);
    s_current_zoom = 18; // Default close-up navigation zoom
    map_view_set_zoom(s_map_view, s_current_zoom);
    map_view_set_center(s_map_view, HZ_DEFAULT_LAT, HZ_DEFAULT_LON);
    map_view_set_follow(s_map_view, false);
    // Push the marker 80px down from center for forward perspective (sees road ahead)
    map_view_set_follow_offset(s_map_view, 80);

    // Touch debugging on parent screen
    lv_obj_add_event_cb(parent_screen, screen_touch_debug_cb, LV_EVENT_PRESSED, NULL);

    // 3. Create Overlays on lv_layer_top()
    lv_obj_t *top_layer = lv_layer_top();

    // ── Sleek Top Turn-by-Turn Card ──
    s_status_card = lv_obj_create(top_layer);
    lv_obj_set_size(s_status_card, SCREEN_WIDTH - 68, 64);
    lv_obj_align(s_status_card, LV_ALIGN_TOP_MID, 0, 26);
    lv_obj_set_style_bg_color(s_status_card, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_opa(s_status_card, LV_OPA_90, 0);
    lv_obj_set_style_radius(s_status_card, 20, 0);
    lv_obj_set_style_border_width(s_status_card, 1, 0);
    lv_obj_set_style_border_color(s_status_card, lv_color_hex(0x334155), 0);
    lv_obj_set_style_pad_all(s_status_card, 6, 0);
    lv_obj_clear_flag(s_status_card, LV_OBJ_FLAG_SCROLLABLE);

    // Turn icon canvas on left
    s_turn_canvas_draw_buf = lv_draw_buf_create(ARROW_CANVAS_W, ARROW_CANVAS_H, LV_COLOR_FORMAT_ARGB8888, LV_STRIDE_AUTO);
    s_turn_icon_canvas = lv_canvas_create(s_status_card);
    lv_canvas_set_draw_buf(s_turn_icon_canvas, s_turn_canvas_draw_buf);
    lv_obj_align(s_turn_icon_canvas, LV_ALIGN_LEFT_MID, 6, 0);
    render_nav_arrow(NAV_ARROW_STRAIGHT);

    // Upper line: road / action
    s_nav_road_lbl = lv_label_create(s_status_card);
    lv_obj_align(s_nav_road_lbl, LV_ALIGN_TOP_LEFT, 56, 4);
    lv_obj_set_width(s_nav_road_lbl, 320);
    lv_label_set_long_mode(s_nav_road_lbl, LV_LABEL_LONG_DOT);
    lv_label_set_text(s_nav_road_lbl, "高德骑行导航");
    lv_obj_set_style_text_color(s_nav_road_lbl, lv_color_hex(0x94A3B8), 0);
    lv_obj_set_style_text_font(s_nav_road_lbl, &font_chinese_16, 0);

    // Lower line: distance to turn
    s_nav_dist_lbl = lv_label_create(s_status_card);
    lv_obj_align(s_nav_dist_lbl, LV_ALIGN_BOTTOM_LEFT, 56, -4);
    lv_obj_set_width(s_nav_dist_lbl, 320);
    lv_label_set_long_mode(s_nav_dist_lbl, LV_LABEL_LONG_DOT);
    lv_label_set_text(s_nav_dist_lbl, "等待路线规划");
    lv_obj_set_style_text_color(s_nav_dist_lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(s_nav_dist_lbl, &font_chinese_20, 0);

    // ── Floating Zoom Pill on Right Edge (+ / Z16 / -) ──
    s_zoom_bar = lv_obj_create(top_layer);
    lv_obj_set_size(s_zoom_bar, 46, 120);
    lv_obj_align(s_zoom_bar, LV_ALIGN_RIGHT_MID, -8, 20);
    lv_obj_set_style_bg_color(s_zoom_bar, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_opa(s_zoom_bar, LV_OPA_90, 0);
    lv_obj_set_style_radius(s_zoom_bar, 23, 0);
    lv_obj_set_style_border_width(s_zoom_bar, 1, 0);
    lv_obj_set_style_border_color(s_zoom_bar, lv_color_hex(0x334155), 0);
    lv_obj_set_style_pad_all(s_zoom_bar, 2, 0);
    lv_obj_clear_flag(s_zoom_bar, LV_OBJ_FLAG_SCROLLABLE);

    // Zoom IN button (+)
    s_zoom_in_btn = lv_button_create(s_zoom_bar);
    lv_obj_set_size(s_zoom_in_btn, 40, 36);
    lv_obj_align(s_zoom_in_btn, LV_ALIGN_TOP_MID, 0, 2);
    lv_obj_set_style_radius(s_zoom_in_btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_zoom_in_btn, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(s_zoom_in_btn, zoom_in_btn_event_cb, LV_EVENT_ALL, NULL);
    lv_obj_t *in_lbl = lv_label_create(s_zoom_in_btn);
    lv_label_set_text(in_lbl, LV_SYMBOL_PLUS);
    lv_obj_center(in_lbl);
    lv_obj_set_style_text_color(in_lbl, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_text_font(in_lbl, &lv_font_montserrat_18, 0);

    // Zoom level text in middle
    s_zoom_lbl = lv_label_create(s_zoom_bar);
    lv_obj_align(s_zoom_lbl, LV_ALIGN_CENTER, 0, 0);
    lv_label_set_text(s_zoom_lbl, "Z16");
    lv_obj_set_style_text_font(s_zoom_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_zoom_lbl, lv_color_hex(0xF8FAFC), 0);

    // Zoom OUT button (-)
    s_zoom_out_btn = lv_button_create(s_zoom_bar);
    lv_obj_set_size(s_zoom_out_btn, 40, 36);
    lv_obj_align(s_zoom_out_btn, LV_ALIGN_BOTTOM_MID, 0, -2);
    lv_obj_set_style_radius(s_zoom_out_btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_zoom_out_btn, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(s_zoom_out_btn, zoom_out_btn_event_cb, LV_EVENT_ALL, NULL);
    lv_obj_t *out_lbl = lv_label_create(s_zoom_out_btn);
    lv_label_set_text(out_lbl, LV_SYMBOL_MINUS);
    lv_obj_center(out_lbl);
    lv_obj_set_style_text_color(out_lbl, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_text_font(out_lbl, &lv_font_montserrat_18, 0);

    // ── Floating Re-center FAB (Bottom-Right) ──
    s_center_btn = lv_button_create(top_layer);
    lv_obj_set_size(s_center_btn, 52, 52);
    lv_obj_align(s_center_btn, LV_ALIGN_BOTTOM_RIGHT, -10, -16);
    lv_obj_set_style_radius(s_center_btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_center_btn, lv_color_hex(0x0284c7), 0);
    lv_obj_set_style_shadow_width(s_center_btn, 16, 0);
    lv_obj_set_style_shadow_color(s_center_btn, lv_color_hex(0x0369a1), 0);
    lv_obj_add_event_cb(s_center_btn, center_btn_event_cb, LV_EVENT_ALL, NULL);

    lv_obj_t *btn_lbl = lv_label_create(s_center_btn);
    lv_label_set_text(btn_lbl, LV_SYMBOL_GPS);
    lv_obj_center(btn_lbl);
    lv_obj_set_style_text_font(btn_lbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(btn_lbl, lv_color_hex(0xffffff), 0);

    ESP_LOGI(TAG, "Map manager initialization complete! (Continuous map_view v2 engine)");
    return true;
}
