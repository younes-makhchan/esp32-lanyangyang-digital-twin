#include "phone_link.h"
#include "launcher.h"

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

#define PHONE_PORT 17380
#define PING_MS    5000

static volatile bool s_connected = false;
static volatile bool s_tap_pending = false;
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
        { "talk", SHEEP_TALK },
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
        if (!on && st != SHEEP_IDLE) sheep_set_state(SHEEP_IDLE);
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
    /* the app's "Start Lan Yangyang": the board leaves its home page and shows the sheep */
    if (doc["show"].is<int>() && !launcher_on_sheep()) {
        Serial.println("[link] the app starts the sheep");
        launcher_start();
    }
    const char *mood = doc["mood"];
    if (mood) { int m = mood_from(mood); if (m >= 0) sheep_set_mood(m); }
    const char *st = doc["s"];
    if (st) { int s = state_from(st); if (s >= 0) sheep_set_state(s); }
    /* new in v1: how he feels, scenes, reactions, the voice's mouth */
    const char *feel = doc["feel"];                    /* the agent's one list: calm, happy, laughing... */
    if (feel && !sheep_feel(feel)) Serial.printf("[link] unknown feeling %s\n", feel);
    const char *emo = doc["emo"];                      /* emotion + level: tests and the demo only */
    if (emo) sheep_emotion(emo, doc["i"] | 0.7f);
    const char *act = doc["act"];
    if (act && !sheep_action(act)) Serial.printf("[link] unknown action %s\n", act);
    const char *ask = doc["ask"];
    if (ask && !sheep_request(ask)) Serial.printf("[link] unknown action %s\n", ask);
    if (doc["clock"].is<float>()) sheep_set_clock(doc["clock"].as<float>());
    const char *react = doc["react"];
    if (react && !sheep_react(react)) Serial.printf("[link] unknown reaction %s\n", react);
    if (doc["nod"].is<int>()) sheep_nod();
    if (doc["cake"].is<int>()) {                       /* 1: a cake (as the board's button); 2: the app's cake story */
        if (doc["cake"].as<int>() == 2) sheep_cake_story(); else sheep_cake();
    }
    /* listening: the child's voice level, what he is talking about, and the end of his turn */
    if (doc["ear"].is<float>()) sheep_hear(doc["ear"].as<float>());
    const char *cue = doc["cue"];
    if (cue && !sheep_cue(cue)) Serial.printf("[link] unknown cue %s\n", cue);
    if (doc["heard"].is<int>()) sheep_heard();
    /* the sheep's own microphone and speaker (src/voice.cpp) */
    if (doc["mic"].is<int>()) voice_mic(doc["mic"].as<int>() != 0);
    if (doc["hush"].is<int>()) voice_hush((uint16_t)doc["hush"].as<int>());
    if (doc["vol"].is<int>()) voice_volume(doc["vol"].as<int>());
    if (doc["vlvl"].is<int>()) voice_level(doc["vlvl"].as<int>());   /* the app's volume setting 1..6 */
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
    char deeds[96];
    sheep_alone_deeds(deeds, sizeof(deeds));
    const int on = launcher_on_sheep() ? 1 : 0;          /* is the sheep on screen yet (the app's Start button) */
    while (nev < 4 && (evs[nev] = sheep_poll_event()) != NULL) nev++;
    rootmaker_display_unlock();
    static int last_on = -1;

    char buf[256];
    for (int i = 0; i < nev; i++) {
        snprintf(buf, sizeof(buf), "{\"ev\":\"%s\"}\n", evs[i]);
        c.print(buf);
        Serial.printf("[link] event %s\n", evs[i]);
    }
    static char last_deeds[96];
    if (strcmp(st, last_st) == 0 && on == last_on && strcmp(deeds, last_deeds) == 0 && millis() - *last_ping < PING_MS) return;
    snprintf(last_deeds, sizeof(last_deeds), "%s", deeds);
    *last_ping = millis();
    last_on = on;
    snprintf(last_st, st_len, "%s", st);
    snprintf(buf, sizeof(buf), "{\"ping\":1,\"st\":\"%s\",\"on\":%d,\"d\":[%.2f,%.2f,%.2f,%.2f,%.2f],\"did\":\"%s\"}\n",
             st, on, d[0], d[1], d[2], d[3], d[4], deeds);   /* did: what he did alone lately */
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
                c.print("{\"tap\":1}\n");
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

bool phone_link_send_tap(void)
{
    if (!s_connected) return false;
    s_tap_pending = true;
    return true;
}
