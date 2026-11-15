#include "phone_link.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <string.h>

#include "rootmaker_display.h"
#include "secrets.h"
#include "sheep.h"
#include "voice.h"

/* The phone's hotspot: WIFI_SSID / WIFI_PASSWORD (HOTSPOT_* only when WIFI_* is not defined). */
#if defined(WIFI_SSID)
#define LINK_SSID WIFI_SSID
#define LINK_PASS WIFI_PASSWORD
#else
#define LINK_SSID HOTSPOT_SSID
#define LINK_PASS HOTSPOT_PASSWORD
#endif

#define PHONE_PORT 8080
#define PING_MS    5000

static volatile bool s_connected = false;
static volatile bool s_tap_pending = false;
static volatile bool s_tap_woke = false;
#define STATUS_MS  500                  /* how often the sheep's state is looked at */

static IPAddress phone_ip(void)
{
#ifdef PHONE_HOST
    IPAddress ip;
    ip.fromString(PHONE_HOST);
    return ip;
#else
    return WiFi.gatewayIP();            /* on the phone's own hotspot, the phone is the gateway */
#endif
}

static int state_from(const char *s)
{
    static const struct { const char *name; int state; } map[] = {
        { "idle", SHEEP_IDLE }, { "listen", SHEEP_LISTEN }, { "think", SHEEP_THINK },
        { "talk", SHEEP_TALK }, { "sleep", SHEEP_SLEEP },   { "happy", SHEEP_HAPPY },
    };
    for (auto &m : map) if (strcmp(s, m.name) == 0) return m.state;
    return -1;
}

static int mood_from(const char *s)
{
    static const struct { const char *name; int mood; } map[] = {
        { "neutral", SHEEP_MOOD_NEUTRAL }, { "happy", SHEEP_MOOD_HAPPY },
        { "sleepy", SHEEP_MOOD_SLEEPY },   { "surprised", SHEEP_MOOD_SURPRISED },
    };
    for (auto &m : map) if (strcmp(s, m.name) == 0) return m.mood;
    return -1;
}

static void set_connected(bool on)
{
    if (s_connected == on) return;
    s_connected = on;
    Serial.printf("[link] phone %s\n", on ? "connected" : "gone");
    if (rootmaker_display_lock(200)) {
        sheep_set_link(on);
        /* phone gone mid-sentence: don't stay frozen listening or talking */
        int st = sheep_get_state();
        if (!on && st != SHEEP_IDLE && st != SHEEP_SLEEP) sheep_set_state(SHEEP_IDLE);
        rootmaker_display_unlock();
    }
}

static void handle_line(const char *line, size_t len)
{
    JsonDocument doc;
    if (deserializeJson(doc, line, len)) {
        Serial.println("[link] bad JSON from phone");
        return;
    }
    if (!rootmaker_display_lock(200)) return;
    /* mood first: a state in the same line (LISTEN) may reset it */
    const char *mood = doc["mood"];
    if (mood) { int m = mood_from(mood); if (m >= 0) sheep_set_mood(m); }
    const char *st = doc["s"];
    if (st) { int s = state_from(st); if (s >= 0) sheep_set_state(s); }
    /* new in v1: how he feels, scenes, reactions, the voice's mouth */
    const char *emo = doc["emo"];
    if (emo) sheep_emotion(emo, doc["i"] | 0.7f);
    const char *act = doc["act"];
    if (act && !sheep_action(act)) Serial.printf("[link] unknown action %s\n", act);
    const char *ask = doc["ask"];
    if (ask && !sheep_request(ask)) Serial.printf("[link] unknown action %s\n", ask);
    if (doc["clock"].is<float>()) sheep_set_clock(doc["clock"].as<float>());
    const char *react = doc["react"];
    if (react && !sheep_react(react)) Serial.printf("[link] unknown reaction %s\n", react);
    if (doc["nod"].is<int>()) sheep_nod();
    /* the sheep's own microphone and speaker (src/voice.cpp) */
    if (doc["mic"].is<int>()) voice_mic(doc["mic"].as<int>() != 0);
    if (doc["hush"].is<int>()) voice_hush((uint16_t)doc["hush"].as<int>());
    if (doc["vol"].is<int>()) voice_volume(doc["vol"].as<int>());
    if (doc["word"].is<int>()) sheep_word(doc["loud"] | -1.0f);
    const char *vis = doc["v"];
    if (vis) sheep_viseme(vis[0], doc["sz"] | 0.8f);
    else if (doc["loud"].is<float>() && !doc["word"].is<int>()) sheep_loud(doc["loud"].as<float>());
    rootmaker_display_unlock();
}

/** His state and drives (every 5 s, at once when the state changes; a write also notices a phone
 *  that went away) and the things he did by himself. */
static void send_status(WiFiClient &c, uint32_t *last_ping, char *last_st, size_t st_len)
{
    float d[5];
    const char *st;
    const char *evs[4];
    int nev = 0;
    if (!rootmaker_display_lock(100)) return;
    st = sheep_status(d);
    while (nev < 4 && (evs[nev] = sheep_poll_event()) != NULL) nev++;
    rootmaker_display_unlock();

    char buf[160];
    for (int i = 0; i < nev; i++) {
        snprintf(buf, sizeof(buf), "{\"ev\":\"%s\"}\n", evs[i]);
        c.print(buf);
        Serial.printf("[link] event %s\n", evs[i]);
    }
    if (strcmp(st, last_st) == 0 && millis() - *last_ping < PING_MS) return;
    *last_ping = millis();
    snprintf(last_st, st_len, "%s", st);
    snprintf(buf, sizeof(buf), "{\"ping\":1,\"st\":\"%s\",\"d\":[%.2f,%.2f,%.2f,%.2f,%.2f]}\n", st, d[0], d[1], d[2], d[3], d[4]);
    c.print(buf);
}

static void link_task(void *arg)
{
    (void)arg;
    char line[256];
    for (;;) {
        if (WiFi.status() != WL_CONNECTED) {
            set_connected(false);
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        WiFiClient c;
        IPAddress ip = phone_ip();
        if (!c.connect(ip, PHONE_PORT, 2000)) {
            vTaskDelay(pdMS_TO_TICKS(2000));            /* the app is not open yet: try again */
            continue;
        }
        c.setNoDelay(true);
        c.print("{\"hello\":1}\n");
        Serial.printf("[link] connected to %s:%d\n", ip.toString().c_str(), PHONE_PORT);
        set_connected(true);
        s_tap_pending = false;
        if (rootmaker_display_lock(200)) {                /* events from while no phone was there are stale */
            while (sheep_poll_event()) {}
            rootmaker_display_unlock();
        }

        size_t n = 0;
        uint32_t last_ping = 0, last_status = 0;
        char last_st[12] = "";
        while (c.connected() && WiFi.status() == WL_CONNECTED) {
            while (c.available()) {
                int ch = c.read();
                if (ch < 0) break;
                if (ch == '\n') {
                    if (n) handle_line(line, n);
                    n = 0;
                } else if (n < sizeof(line) - 1) {
                    line[n++] = (char)ch;
                }
            }
            if (s_tap_pending) {
                s_tap_pending = false;
                c.print(s_tap_woke ? "{\"tap\":1,\"woke\":1}\n" : "{\"tap\":1}\n");
            }
            if (millis() - last_status >= STATUS_MS) {
                last_status = millis();
                send_status(c, &last_ping, last_st, sizeof(last_st));
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        c.stop();
        set_connected(false);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void phone_link_start(void)
{
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);                               /* lower latency: words should move the mouth now */
    WiFi.setAutoReconnect(true);
    WiFi.begin(LINK_SSID, LINK_PASS);
    Serial.printf("[link] joining hotspot \"%s\"\n", LINK_SSID);
    xTaskCreatePinnedToCore(link_task, "phone_link", 8 * 1024, NULL, 4, NULL, 0);
}

IPAddress phone_link_ip(void)
{
    return phone_ip();
}

bool phone_link_connected(void)
{
    return s_connected;
}

bool phone_link_send_tap(bool woke)
{
    if (!s_connected) return false;
    s_tap_woke = woke;
    s_tap_pending = true;
    return true;
}
