#include "voice.h"

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <math.h>
#include <string.h>

#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "freertos/semphr.h"

#include "ci1302.h"
#include "phone_link.h"
#include "rootmaker_display.h"
#include "sheep.h"

#define VOICE_UART   1
#define VOICE_TX     37
#define VOICE_RX     36
#define VOICE_BAUD   921600

#define AUDIO_PORT   17381
#define RING_BYTES   (256 * 1024)       /* 8 s of 16 kHz speech, in PSRAM */
#define CHUNK        1024               /* bytes per write to the chip (32 ms) */
#define MAX_PAYLOAD  4096
#define N_EVENTS     64
#define REC_MAX_MS   20000              /* a recording never runs longer than this */
#define DRAIN_MS     1500               /* after the last audio: wait this long at most for the chip */

/* ------------------------------------------------------------------ shared state */

static volatile bool s_ready = false;

/* requests from other tasks, done by the play task (the only one that talks to the chip) */
static volatile bool s_mic_want = false;
static volatile bool s_mic_change = false;
static volatile int  s_vol_want = -1;              /* chip volume 1..7 to set (-1 = nothing new) */
static volatile int32_t s_hushed = -1;       /* replies with an epoch <= this are dropped */
static volatile bool s_hush_pending = false;
static volatile bool s_recording = false;
static volatile uint32_t s_packets = 0;      /* microphone packets in the current recording */

/* frames to the phone: written by the chip callback and the play task, sent by the link task */
typedef struct { uint8_t type; uint8_t len; uint8_t data[124]; } out_frame_t;
static QueueHandle_t s_outq;

/* the speaker's audio: one writer (link task), one reader (play task); counters only grow */
static uint8_t *s_ring;
static uint32_t s_wr, s_rd;
typedef struct { uint32_t pos; uint8_t type; uint16_t val; } event_t;   /* 'B' epoch, 'M' mark, 'F' */
static event_t s_ev[N_EVENTS];
static uint32_t s_ev_wr, s_ev_rd;
static SemaphoreHandle_t s_lock;

static void post(uint8_t type, const void *data, size_t n)
{
    out_frame_t f;
    f.type = type;
    f.len = n > sizeof(f.data) ? sizeof(f.data) : (uint8_t)n;
    if (f.len) memcpy(f.data, data, f.len);
    xQueueSend(s_outq, &f, 0);                   /* full (no phone): dropped */
}

static void post16(uint8_t type, uint16_t v)
{
    uint8_t b[2] = { (uint8_t)(v & 0xff), (uint8_t)(v >> 8) };
    post(type, b, 2);
}

static void command(uint16_t cmd)
{
    ci1302_protocol_write_bytes(cmd, NULL, 0, UART_VERSION, DEF_FILL);
}

static bool push_audio(const uint8_t *p, size_t n);
static bool push_event(uint8_t type, uint16_t val);

/* ------------------------------------------------------------------ the chip */

/** Called by the protocol library's receive task. */
#ifdef VOICE_SELFTEST
static uint8_t *s_dump;                      /* the self test's recording, printed for tools */
static volatile uint32_t s_dump_n;
#endif
static void on_audio(ci1302_audio_status_t st, uint8_t *data, uint32_t len)
{
    switch (st) {
    case CI1302_AUDIO_RUNNING:
        /* one Opus packet of 80 or 120 bytes, maybe followed by 2 bytes of loudness (this board's
           chip sends 80 + 2) */
        if (len == 82 || len == 122) len -= 2;
        if (len == 80 || len == 120) {
            post('O', data, len);
            s_packets++;
#ifdef VOICE_SELFTEST
            if (s_dump && s_dump_n + 1 + len <= 32000) { s_dump[s_dump_n] = (uint8_t)len; memcpy(s_dump + s_dump_n + 1, data, len); s_dump_n += 1 + len; }
#endif
        }
        break;
    case CI1302_AUDIO_END:
        if (s_recording) { s_recording = false; post('E', NULL, 0); }
        break;
    case CI1302_AUDIO_WAKEUP:
        post('W', NULL, 0);
        break;
    default:
        break;
    }
}

static void set_loud(float level)
{
    static float last = -1;
    static uint32_t last_ms = 0;
    if (level == 0 && last == 0 && millis() - last_ms < 100) return;   /* silence: 10x a second is enough */
    last = level;
    last_ms = millis();
    if (rootmaker_display_lock(20)) {
        sheep_loud(level);
        rootmaker_display_unlock();
    }
}

static float chunk_loudness(const uint8_t *pcm, size_t n)
{
    const int16_t *s = (const int16_t *)pcm;
    size_t k = n / 2;
    if (!k) return 0;
    double sum = 0;
    for (size_t i = 0; i < k; i++) sum += (double)s[i] * s[i];
    float rms = sqrtf((float)(sum / k)) / 32768.0f;
    float level = rms * 5.0f;                    /* speech rms ~0.05..0.2 -> 0.25..1 */
    return level > 1 ? 1 : level;
}

/** Drop what is queued for replies up to the hushed epoch; a newer reply that already started stays. */
static void drop_hushed(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t keep_rd = s_wr, keep_ev = s_ev_wr;
    for (uint32_t i = s_ev_rd; i != s_ev_wr; i++) {
        const event_t &e = s_ev[i % N_EVENTS];
        if (e.type == 'B' && (int32_t)e.val > s_hushed) { keep_rd = e.pos; keep_ev = i; break; }
    }
    s_rd = keep_rd;
    s_ev_rd = keep_ev;
    xSemaphoreGive(s_lock);
}

static void play_task(void *arg)
{
    (void)arg;
    log_i("[voice] internal RAM free %u, largest block %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
          (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    ci1302_init(VOICE_UART, VOICE_TX, VOICE_RX, -1, 0xff, VOICE_BAUD);
    ci1302_set_audio_recv_callback(on_audio);
    for (int tries = 0; !ci1302_wait_startup(10000); tries++) {
        /* the chip says "ready" once when it powers up: after a reset of the ESP32 alone it stays
           quiet, so it is asked for its version instead */
        char *v = ci1302_get_version();
        log_w("[voice] no ready message from the voice chip (try %d, version \"%s\", rx errors %u)",
              tries, v ? v : "", (unsigned)ci1302_protocol_get_rx_error_count());
        if (v && v[0] && strcmp(v, "Unknown") != 0) break;
        vTaskDelay(pdMS_TO_TICKS(tries < 5 ? 1000 : 10000));
    }
    char *ver = ci1302_get_version();
    log_i("[voice] chip ready, firmware %s", ver ? ver : "?");
    ci1302_set_volume((uint8_t)(voice_level_load() + 1));   /* the saved level (1..6) -> chip 2..7 */
    s_ready = true;
    uint8_t one = 1;
    post('H', &one, 1);

#ifdef VOICE_SELFTEST
    {   /* build with -DVOICE_SELFTEST: a 1 s tone from the speaker, then 3 s of recording */
        int16_t *tone = (int16_t *)heap_caps_malloc(32000, MALLOC_CAP_SPIRAM);
        for (int i = 0; i < 16000; i++) tone[i] = (int16_t)(8000 * sinf(2 * (float)M_PI * 440 * i / 16000));
        s_dump = (uint8_t *)heap_caps_malloc(32000, MALLOC_CAP_SPIRAM);
        s_dump_n = 0;
        log_i("[voice] self test: 3 s recording at boot (speak now)");
        command(SET_AUDIO_START_RECORD);
        s_recording = true; s_packets = 0;
        vTaskDelay(pdMS_TO_TICKS(3000));
        command(SET_AUDIO_STOP_RECORD);
        s_recording = false;
        log_i("[voice] self test: %u packets", (unsigned)s_packets);
        uint8_t *d = s_dump;
        s_dump = NULL;
        for (uint32_t i = 0; d && i < s_dump_n;) {          /* OPUS <hex>: tools decode it */
            uint32_t n = d[i];
            char line[2 * 120 + 8];
            for (uint32_t k = 0; k < n; k++) sprintf(line + 2 * k, "%02x", d[i + 1 + k]);
            log_i("OPUS %s", line);
            vTaskDelay(1);
            i += 1 + n;
        }
        s_hushed = -1;
        push_event('B', 1);
        push_audio((const uint8_t *)tone, 32000);
        heap_caps_free(tone);
        push_event('F', 0);
        log_i("[voice] self test: tone queued");
    }
    uint32_t selftest_t = 0;
#endif
    static uint8_t buf[CHUNK];
    bool playing = false, started = false, finish = false;
    uint16_t epoch = 0;
    uint32_t rec_t0 = 0, last_write = 0;

    for (;;) {
        /* 1. be quiet now */
        if (s_hush_pending) {
            s_hush_pending = false;
            drop_hushed();
            if (playing) { command(NET_PLAY_STOP); playing = false; set_loud(0); }
            started = false;
            finish = false;
        }
        /* 2. the microphone */
        if (s_mic_change) {
            s_mic_change = false;
            if (s_mic_want && !s_recording) {
                if (playing) { command(NET_PLAY_STOP); playing = false; set_loud(0); }
                command(SET_AUDIO_START_RECORD);
                s_recording = true;
                s_packets = 0;
                rec_t0 = millis();
                log_i("[voice] recording");
            } else if (!s_mic_want && s_recording) {
                command(SET_AUDIO_STOP_RECORD);
                s_recording = false;
                log_i("[voice] recording stopped, %u packets in %lu ms", (unsigned)s_packets, (unsigned long)(millis() - rec_t0));
            }
        }
        if (s_recording && millis() - rec_t0 > REC_MAX_MS) {
            command(SET_AUDIO_STOP_RECORD);
            s_recording = false;
            post('E', NULL, 0);
        }
#ifdef VOICE_SELFTEST
        if (selftest_t && millis() - selftest_t > 3000 && s_recording) voice_mic(false);
#endif
        if (s_vol_want > 0) {
            int v = s_vol_want;
            s_vol_want = -1;
            ci1302_set_volume((uint8_t)v);
            log_i("[voice] volume: chip level %d", v);
        }

        /* 3. marks that the audio has reached */
        uint32_t avail, limit;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        while (s_ev_rd != s_ev_wr && s_ev[s_ev_rd % N_EVENTS].pos <= s_rd) {
            event_t e = s_ev[s_ev_rd % N_EVENTS];
            s_ev_rd++;
            if (e.type == 'B') { epoch = e.val; started = false; finish = false; }
            else if (e.type == 'M') post16('M', e.val);
            else if (e.type == 'F') finish = true;
        }
        limit = s_ev_rd != s_ev_wr ? s_ev[s_ev_rd % N_EVENTS].pos : s_wr;   /* stop at the next mark */
        avail = limit - s_rd;
        uint32_t rd = s_rd;
        xSemaphoreGive(s_lock);

        /* 4. speak */
        if (avail >= 2 && !s_recording) {
            size_t n = avail > CHUNK ? CHUNK : (avail & ~1u);
            if (!playing || !ci1302_audio_in_playing()) {
                ci1302_audio_write_start();
                playing = true;
            }
            uint32_t t0 = millis();
            bool ok = true;
            while (!ci1302_flow_get_write_enable(n)) {
                if (s_hush_pending || s_mic_change || millis() - t0 > 1000) { ok = false; break; }
                vTaskDelay(pdMS_TO_TICKS(5));
            }
            if (!ok) {
                if (!s_hush_pending && !s_mic_change) {     /* the chip did not ask: start over */
                    log_i("[voice] speaker did not ask for data, restarting");
                    playing = false;
                }
                continue;
            }
            for (size_t i = 0; i < n; i++) buf[i] = s_ring[(rd + i) % RING_BYTES];
            ci1302_write_audio_data(buf, n);
            uart_wait_tx_done((uart_port_t)VOICE_UART, pdMS_TO_TICKS(200));
            xSemaphoreTake(s_lock, portMAX_DELAY);
            if (s_rd == rd) s_rd = rd + n;           /* a hush meanwhile already moved it */
            xSemaphoreGive(s_lock);
            last_write = millis();
            set_loud(chunk_loudness(buf, n));
            if (!started) { started = true; post16('T', epoch); }
            continue;
        }

        /* 5. said to the end */
        if (finish && avail == 0) {
            finish = false;
            if (playing) {
                ci1302_audio_write_stop();
                while (ci1302_audio_in_playing() && millis() - last_write < DRAIN_MS && !s_hush_pending)
                    vTaskDelay(pdMS_TO_TICKS(10));
                log_i("[voice] reply %u said (drain %lu ms)", epoch, (unsigned long)(millis() - last_write));
                playing = false;
            }
            set_loud(0);
            if (!s_hush_pending) post16('D', epoch);
#ifdef VOICE_SELFTEST
            if (epoch == 1 && !selftest_t) { vTaskDelay(pdMS_TO_TICKS(800)); selftest_t = millis(); voice_mic(true); }
#endif
            continue;
        }
        if (playing && millis() - last_write > 120) set_loud(0);   /* waiting for the next sentence */
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

/* ------------------------------------------------------------------ the phone */

/** Queues audio, or a mark, for the speaker; false when there is no room yet. */
static bool push_audio(const uint8_t *p, size_t n)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t used = s_wr - s_rd;
    uint32_t wr = s_wr;
    xSemaphoreGive(s_lock);
    if (RING_BYTES - used < n) return false;
    for (size_t i = 0; i < n; i++) s_ring[(wr + i) % RING_BYTES] = p[i];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_wr = wr + n;
    xSemaphoreGive(s_lock);
    return true;
}

static bool push_event(uint8_t type, uint16_t val)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = s_ev_wr - s_ev_rd < N_EVENTS;
    if (ok) s_ev[s_ev_wr++ % N_EVENTS] = { s_wr, type, val };
    xSemaphoreGive(s_lock);
    return ok;
}

/** One frame from the phone; false = no room yet, try the same frame again later. */
static bool handle_frame(uint8_t type, const uint8_t *p, size_t n, int32_t *in_epoch)
{
    uint16_t v = n >= 2 ? (uint16_t)(p[0] | (p[1] << 8)) : 0;
    if (type == 'B') {
        *in_epoch = v;
        if ((int32_t)v <= s_hushed) return true;
        return push_event('B', v);
    }
    if (*in_epoch <= s_hushed) return true;      /* a reply the phone already took back */
    switch (type) {
    case 'P': return push_audio(p, n & ~1u);
    case 'M': return push_event('M', v);
    case 'F': return push_event('F', 0);
    default:  return true;
    }
}

static void link_task(void *arg)
{
    (void)arg;
    static uint8_t payload[MAX_PAYLOAD];
    for (;;) {
        if (WiFi.status() != WL_CONNECTED) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
        WiFiClient c;
        if (!c.connect(phone_link_ip(), AUDIO_PORT, 2000)) { vTaskDelay(pdMS_TO_TICKS(2000)); continue; }
        c.setNoDelay(true);
        log_i("[voice] audio link to %s:%d", phone_link_ip().toString().c_str(), AUDIO_PORT);

        /* a new phone session: its epochs start again */
        xQueueReset(s_outq);
        s_hushed = 0x7fffffff;
        s_hush_pending = true;                    /* drop whatever the last session left */
        while (s_hush_pending && s_ready) vTaskDelay(pdMS_TO_TICKS(5));
        s_hushed = -1;
        uint8_t ready = s_ready ? 1 : 0;
        uint8_t hello[4] = { 'H', 1, 0, ready };
        c.write(hello, sizeof(hello));

        uint8_t hdr[3];
        size_t hdr_n = 0, len = 0, got = 0;
        int32_t in_epoch = -1;
        bool held = false;                        /* a complete frame waits for room */
        while (c.connected() && WiFi.status() == WL_CONNECTED) {
            bool busy = false;
            out_frame_t f;
            while (xQueueReceive(s_outq, &f, 0) == pdTRUE) {
                uint8_t h[3] = { f.type, f.len, 0 };
                c.write(h, 3);
                if (f.len) c.write(f.data, f.len);
                busy = true;
            }
            if (held) {
                if (handle_frame(hdr[0], payload, len, &in_epoch)) { held = false; hdr_n = 0; busy = true; }
            } else if (hdr_n < 3) {
                int r = c.read(hdr + hdr_n, 3 - hdr_n);
                if (r > 0) {
                    hdr_n += r;
                    busy = true;
                    if (hdr_n == 3) {
                        len = hdr[1] | (hdr[2] << 8);
                        got = 0;
                        if (len > MAX_PAYLOAD) { log_i("[voice] bad frame, reconnecting"); break; }
                    }
                }
            }
            if (!held && hdr_n == 3) {
                if (got < len) {
                    int r = c.read(payload + got, len - got);
                    if (r > 0) { got += r; busy = true; }
                }
                if (got == len) {
                    if (handle_frame(hdr[0], payload, len, &in_epoch)) hdr_n = 0;
                    else held = true;
                    busy = true;
                }
            }
            if (!busy) vTaskDelay(pdMS_TO_TICKS(2));
        }
        c.stop();
        log_i("[voice] audio link gone");
        voice_hush(0x7fff);                        /* no phone: stop talking and listening */
        voice_mic(false);
    }
}

/* ------------------------------------------------------------------ API */

void voice_start(void)
{
    s_ring = (uint8_t *)heap_caps_malloc(RING_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_lock = xSemaphoreCreateMutex();
    s_outq = xQueueCreate(64, sizeof(out_frame_t));
    if (!s_ring || !s_lock || !s_outq) {
        log_i("[voice] out of memory, no voice");
        return;
    }
    /* stacks in PSRAM: internal RAM is short (the screen's DMA buffers, WiFi, the chip's own tasks) */
    const UBaseType_t caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    if (xTaskCreatePinnedToCoreWithCaps(play_task, "voice_play", 6 * 1024, NULL, 6, NULL, 0, caps) != pdPASS ||
        xTaskCreatePinnedToCoreWithCaps(link_task, "voice_link", 6 * 1024, NULL, 4, NULL, 0, caps) != pdPASS)
        log_e("[voice] could not start the voice tasks");
}

bool voice_ready(void) { return s_ready; }

void voice_mic(bool on)
{
    s_mic_want = on;
    s_mic_change = true;
}

void voice_hush(uint16_t epoch)
{
    if ((int32_t)epoch > s_hushed) s_hushed = epoch;
    s_hush_pending = true;
}

void voice_volume(int percent)
{
    if (percent < 1) percent = 1;
    if (percent > 100) percent = 100;
    s_vol_want = 1 + percent * 6 / 100;
}

/* The volume setting the app shows: 1..6 = chip 2..7 (chip 1 is almost silent). Saved in flash. */
int voice_level_load(void)
{
    Preferences p;
    int lvl = VOICE_LEVEL_MAX;
    if (p.begin("sheep", true)) { lvl = p.getInt("vlvl", VOICE_LEVEL_MAX); p.end(); }
    if (lvl < 1) lvl = 1;
    if (lvl > VOICE_LEVEL_MAX) lvl = VOICE_LEVEL_MAX;
    return lvl;
}

void voice_level(int level)
{
    if (level < 1) level = 1;
    if (level > VOICE_LEVEL_MAX) level = VOICE_LEVEL_MAX;
    s_vol_want = level + 1;
    if (level != voice_level_load()) {
        Preferences p;
        if (p.begin("sheep", false)) { p.putInt("vlvl", level); p.end(); }
    }
}
