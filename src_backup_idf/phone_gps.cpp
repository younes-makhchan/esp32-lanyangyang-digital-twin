#include "phone_gps.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_http_server.h"
#include "esp_timer.h"
#include "cJSON.h"
#include "amap_companion_html.h"

static const char *TAG = "PHONE_GPS";

#define WIFI_AP_SSID       "ESP32-Hangzhou-Map"
#define WIFI_AP_CHANNEL    1
#define WIFI_AP_MAX_CONN   4

#define WIFI_STA_SSID      "303"
#define WIFI_STA_PASS      "jinriquan1992"

static phone_gps_fix_t s_latest_fix = {0};
static phone_gps_cb_t s_fix_cb = NULL;
static phone_route_cb_t s_route_cb = NULL;
static httpd_handle_t s_server = NULL;
static bool s_sta_connected = false;

static esp_err_t index_get_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *)AMAP_COMPANION_HTML_GZ, AMAP_COMPANION_HTML_GZ_LEN);
    return ESP_OK;
}

static esp_err_t gps_post_handler(httpd_req_t *req)
{
    char buf[256];
    int total_len = req->content_len;
    if (total_len >= sizeof(buf)) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    int received = httpd_req_recv(req, buf, total_len);
    if (received <= 0) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (root) {
        cJSON *j_lat = cJSON_GetObjectItem(root, "lat");
        cJSON *j_lon = cJSON_GetObjectItem(root, "lon");
        cJSON *j_acc = cJSON_GetObjectItem(root, "accuracy");
        cJSON *j_spd = cJSON_GetObjectItem(root, "speed");
        cJSON *j_hdg = cJSON_GetObjectItem(root, "heading");
        cJSON *j_tdist = cJSON_GetObjectItem(root, "turn_dist");
        cJSON *j_tangle = cJSON_GetObjectItem(root, "turn_angle");
        cJSON *j_road = cJSON_GetObjectItem(root, "road");
        cJSON *j_nroad = cJSON_GetObjectItem(root, "next_road");

        if (j_lat && j_lon) {
            s_latest_fix.lat = j_lat->valuedouble;
            s_latest_fix.lon = j_lon->valuedouble;
            s_latest_fix.accuracy_m = j_acc ? (float)j_acc->valuedouble : 0.0f;
            s_latest_fix.speed_mps = j_spd ? (j_spd->valuedouble / 3.6) : 0.0;
            s_latest_fix.heading_deg = j_hdg ? j_hdg->valuedouble : 0.0;
            s_latest_fix.valid = true;
            s_latest_fix.last_update_ms = esp_timer_get_time() / 1000;

            if (j_tdist) {
                s_latest_fix.has_guidance = true;
                s_latest_fix.turn_dist_m = j_tdist->valueint;
                s_latest_fix.turn_angle = j_tangle ? j_tangle->valueint : 0;
                if (j_road && j_road->valuestring) {
                    strncpy(s_latest_fix.cur_road, j_road->valuestring, sizeof(s_latest_fix.cur_road) - 1);
                } else {
                    s_latest_fix.cur_road[0] = '\0';
                }
                if (j_nroad && j_nroad->valuestring) {
                    strncpy(s_latest_fix.next_road, j_nroad->valuestring, sizeof(s_latest_fix.next_road) - 1);
                } else {
                    s_latest_fix.next_road[0] = '\0';
                }
            } else {
                s_latest_fix.has_guidance = false;
            }

            ESP_LOGD(TAG, "GPS Fix: lat=%.6f, lon=%.6f, hdg=%.1f",
                     s_latest_fix.lat, s_latest_fix.lon, s_latest_fix.heading_deg);

            if (s_fix_cb) {
                s_fix_cb(&s_latest_fix);
            }
        }
        cJSON_Delete(root);
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, "{\"status\":\"ok\"}", 15);
    return ESP_OK;
}

static esp_err_t route_post_handler(httpd_req_t *req)
{
    int total_len = req->content_len;
    if (total_len <= 0 || total_len > 32768) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    char *buf = (char *)malloc(total_len + 1);
    if (!buf) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    int received = 0;
    while (received < total_len) {
        int r = httpd_req_recv(req, buf + received, total_len - received);
        if (r <= 0) break;
        received += r;
    }
    buf[received] = '\0';

    cJSON *root = cJSON_Parse(buf);
    free(buf);

    if (root) {
        cJSON *j_name = cJSON_GetObjectItem(root, "dest_name");
        cJSON *j_dlat = cJSON_GetObjectItem(root, "dest_lat");
        cJSON *j_dlon = cJSON_GetObjectItem(root, "dest_lon");
        cJSON *j_wpts = cJSON_GetObjectItem(root, "waypoints");
        cJSON *j_tls  = cJSON_GetObjectItem(root, "traffic_lights");

        if (j_wpts && cJSON_IsArray(j_wpts)) {
            int count = cJSON_GetArraySize(j_wpts);
            if (count >= 2) {
                double *lats = (double *)malloc(count * sizeof(double));
                double *lons = (double *)malloc(count * sizeof(double));
                if (lats && lons) {
                    int valid_pts = 0;
                    for (int i = 0; i < count; i++) {
                        cJSON *pt = cJSON_GetArrayItem(j_wpts, i);
                        if (pt && cJSON_IsArray(pt) && cJSON_GetArraySize(pt) >= 2) {
                            cJSON *lng = cJSON_GetArrayItem(pt, 0);
                            cJSON *lat = cJSON_GetArrayItem(pt, 1);
                            if (lng && lat) {
                                lons[valid_pts] = lng->valuedouble;
                                lats[valid_pts] = lat->valuedouble;
                                valid_pts++;
                            }
                        }
                    }

                    // Parse optional traffic lights
                    double *tl_lats = NULL;
                    double *tl_lons = NULL;
                    int tl_count = 0;
                    if (j_tls && cJSON_IsArray(j_tls)) {
                        int num_tl = cJSON_GetArraySize(j_tls);
                        if (num_tl > 0) {
                            tl_lats = (double *)malloc(num_tl * sizeof(double));
                            tl_lons = (double *)malloc(num_tl * sizeof(double));
                            if (tl_lats && tl_lons) {
                                for (int i = 0; i < num_tl; i++) {
                                    cJSON *tl = cJSON_GetArrayItem(j_tls, i);
                                    if (tl && cJSON_IsArray(tl) && cJSON_GetArraySize(tl) >= 2) {
                                        cJSON *lng = cJSON_GetArrayItem(tl, 0);
                                        cJSON *lat = cJSON_GetArrayItem(tl, 1);
                                        if (lng && lat) {
                                            tl_lons[tl_count] = lng->valuedouble;
                                            tl_lats[tl_count] = lat->valuedouble;
                                            tl_count++;
                                        }
                                    }
                                }
                            }
                        }
                    }

                    if (valid_pts >= 2 && s_route_cb) {
                        phone_route_t r = {0};
                        if (j_name && j_name->valuestring) {
                            strncpy(r.dest_name, j_name->valuestring, sizeof(r.dest_name) - 1);
                        } else {
                            strcpy(r.dest_name, "目的地");
                        }
                        r.dest_lat = j_dlat ? j_dlat->valuedouble : lats[valid_pts - 1];
                        r.dest_lon = j_dlon ? j_dlon->valuedouble : lons[valid_pts - 1];
                        r.lats = lats;
                        r.lons = lons;
                        r.point_count = valid_pts;
                        r.tl_lats = tl_lats;
                        r.tl_lons = tl_lons;
                        r.tl_count = tl_count;

                        ESP_LOGI(TAG, "Received Route to '%s' with %d waypoints, %d traffic lights",
                                 r.dest_name, valid_pts, tl_count);
                        s_route_cb(&r);
                    }
                    if (tl_lats) free(tl_lats);
                    if (tl_lons) free(tl_lons);
                    free(lats);
                    free(lons);
                } else {
                    if (lats) free(lats);
                    if (lons) free(lons);
                }
            }
        }
        cJSON_Delete(root);
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, "{\"status\":\"ok\"}", 15);
    return ESP_OK;
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
        ESP_LOGI(TAG, "Wi-Fi STA connecting to '%s'...", WIFI_STA_SSID);
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        s_sta_connected = false;
        ESP_LOGW(TAG, "Wi-Fi STA disconnected from '%s'. Reconnecting in 3s...", WIFI_STA_SSID);
        vTaskDelay(pdMS_TO_TICKS(3000));
        esp_wifi_connect();
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        s_sta_connected = true;
        ESP_LOGI(TAG, "Wi-Fi STA Connected! IP: " IPSTR, IP2STR(&event->ip_info.ip));
    }
}

static void wifi_init_dual_mode(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    esp_netif_create_default_wifi_ap();
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    wifi_config_t ap_config = {0};
    strcpy((char *)ap_config.ap.ssid, WIFI_AP_SSID);
    ap_config.ap.ssid_len = strlen(WIFI_AP_SSID);
    ap_config.ap.channel = WIFI_AP_CHANNEL;
    ap_config.ap.authmode = WIFI_AUTH_OPEN;
    ap_config.ap.max_connection = WIFI_AP_MAX_CONN;

    wifi_config_t sta_config = {0};
    strcpy((char *)sta_config.sta.ssid, WIFI_STA_SSID);
    strcpy((char *)sta_config.sta.password, WIFI_STA_PASS);
    sta_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "Wi-Fi Dual Mode started. SoftAP: %s (192.168.4.1), STA target: %s",
             WIFI_AP_SSID, WIFI_STA_SSID);
}

static void start_webserver(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 8;
    config.stack_size = 12288;

    if (httpd_start(&s_server, &config) == ESP_OK) {
        httpd_uri_t index_uri = {
            .uri = "/",
            .method = HTTP_GET,
            .handler = index_get_handler,
            .user_ctx = NULL
        };
        httpd_register_uri_handler(s_server, &index_uri);

        httpd_uri_t gps_uri = {
            .uri = "/api/gps",
            .method = HTTP_POST,
            .handler = gps_post_handler,
            .user_ctx = NULL
        };
        httpd_register_uri_handler(s_server, &gps_uri);

        httpd_uri_t route_uri = {
            .uri = "/api/route",
            .method = HTTP_POST,
            .handler = route_post_handler,
            .user_ctx = NULL
        };
        httpd_register_uri_handler(s_server, &route_uri);

        ESP_LOGI(TAG, "HTTP Server started on port %d with AMap companion UI", config.server_port);
    }
}

bool phone_gps_start(phone_gps_cb_t gps_cb, phone_route_cb_t route_cb)
{
    s_fix_cb = gps_cb;
    s_route_cb = route_cb;
    wifi_init_dual_mode();
    start_webserver();
    return true;
}

void phone_gps_get_latest(phone_gps_fix_t *out_fix)
{
    if (out_fix) {
        *out_fix = s_latest_fix;
    }
}

bool phone_gps_is_active(void)
{
    if (!s_latest_fix.valid) return false;
    uint32_t now = esp_timer_get_time() / 1000;
    return (now - s_latest_fix.last_update_ms) < 5000;
}

bool phone_gps_is_wifi_connected(void)
{
    return s_sta_connected;
}
