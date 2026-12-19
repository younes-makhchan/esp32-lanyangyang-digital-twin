#include "sheep.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_memory_utils.h>
#include <math.h>
#include <string.h>

#include "character/character.h"
#include "render3d.h"
#include "sheep_model.h"

#if !__has_include("model_data.h")
#error "No converted model: run scripts/glb_to_model.py (see README) to make src/model_data.c/.h"
#endif

#define W         240
#define H         240
#define FRAME_MS  16
#define BG_HEX    0x000000

static lv_obj_t     *s_scr = NULL, *s_canvas = NULL;
static lv_obj_t     *s_z[3] = { NULL, NULL, NULL };
static lv_obj_t     *s_mark = NULL;             /* "?", "!", a note: next to his head */
static lv_timer_t   *s_timer = NULL;
static uint16_t     *s_px = NULL, *s_zb = NULL;
static lv_draw_buf_t s_dbuf;
static uint16_t      s_bg;
static r3d_box_t     s_prev = { 0, 0, -1, -1 };

static uint32_t s_t0 = 0, s_last_ms = 0;
static uint32_t s_fps_t0 = 0, s_frames = 0, s_render_us = 0, s_pose_us = 0, s_xf_us = 0;
static sheep_tap_cb_t s_tap_cb = NULL;

/* ------------------------------------------------------------------ names */

static const ch_state_t TO_CH[SHEEP_STATE_COUNT] = { ST_IDLE, ST_LISTEN, ST_TALK, ST_THINK };

static int from_ch(ch_state_t s)
{
    for (int i = 0; i < SHEEP_STATE_COUNT; i++) if (TO_CH[i] == s) return i;
    return SHEEP_IDLE;
}

static int find_emotion(const char *n)
{
    for (int i = 0; i < EMO_COUNT; i++) if (!strcmp(n, ch_emotion_name((ch_emotion_t)i))) return i;
    if (!strcmp(n, "neutral")) return EMO_CALM;
    return -1;
}

static int find_action(const char *n)
{
    for (int i = 1; i < ACT_COUNT; i++) if (!strcmp(n, ch_action_name((ch_action_t)i))) return i;
    return -1;
}

static int find_react(const char *n)
{
    static const char *names[RE_COUNT] = { "drool", "scared", "giggle", "worried", "question", "surprise", "love" };
    for (int i = 0; i < RE_COUNT; i++) if (!strcmp(n, names[i])) return i;
    return -1;
}

/* ------------------------------------------------------------------ scene test (no phone: a tap = next scene) */

/* drive scenes (last field): he then acts on his own - "sleepy" yawns and falls asleep within ~20 s,
 * "hungry" rubs his belly and drools, "bored" looks around and calls you, "fear" trembles. */
typedef struct { int state; const char *emo; float inten; const char *act; const char *drive; } demo_t;
static const demo_t DEMO[] = {
    { SHEEP_IDLE,   "calm",    0,    "wave" },
    { SHEEP_IDLE,   "calm",    0,    "yawn" },
    { SHEEP_IDLE,   "calm",    0,    "belly-rub" },
    { SHEEP_IDLE,   "calm",    0,    "scratch-head" },
    { SHEEP_IDLE,   "calm",    0,    "hum" },
    { SHEEP_IDLE,   "calm",    0,    "eat" },
    { SHEEP_IDLE,   "calm",    0,    "look-around" },
    { SHEEP_LISTEN, "calm",    0,    NULL },
    { SHEEP_THINK,  "calm",    0,    "scratch-head" },
    { SHEEP_TALK,   "calm",    0.5f, NULL },
    { SHEEP_TALK,   "happy",   0.8f, NULL },
    { SHEEP_TALK,   "excited", 0.9f, "cheer" },
    { SHEEP_TALK,   "angry",   0.9f, "stomp" },
    { SHEEP_TALK,   "scared",  0.9f, "hide" },
    { SHEEP_TALK,   "sad",     0.8f, "cry" },
    { SHEEP_TALK,   "shy",     0.8f, "shy" },
    { SHEEP_TALK,   "smug",    0.8f, NULL },
    { SHEEP_TALK,   "sleepy",  0.8f, "yawn" },
    { SHEEP_IDLE,   "happy",   0.8f, "laugh" },
    { SHEEP_IDLE,   "scared",  0.8f, "shiver" },
    { SHEEP_IDLE,   "calm",    0,    "jump" },
    { SHEEP_IDLE,   "calm",    0,    NULL,   "sleepy" },
    { SHEEP_IDLE,   "calm",    0,    NULL,   "hungry" },
    { SHEEP_IDLE,   "calm",    0,    NULL,   "bored" },
    { SHEEP_IDLE,   "calm",    0,    NULL,   "fear" },
};
static int s_demo = -1;

static void demo_next(void)
{
    s_demo = (s_demo + 1) % (int)(sizeof(DEMO) / sizeof(DEMO[0]));
    const demo_t &d = DEMO[s_demo];
    sheep_emotion(d.emo, d.inten);
    sheep_set_state(d.state);
    if (d.act) sheep_action(d.act);
    for (int i = 0; i < DR_COUNT; i++) ch_set_drive((ch_drive_t)i, i == DR_SLEEPY ? 0.35f : (i == DR_HUNGRY || i == DR_JOY ? 0.3f : 0));
    if (d.drive) {
        for (int i = 0; i < DR_COUNT; i++) if (!strcmp(d.drive, ch_drive_name((ch_drive_t)i))) ch_set_drive((ch_drive_t)i, 0.95f);
        if (!strcmp(d.drive, "fear")) ch_set_emotion(EMO_SCARED, 0.6f);
        if (!strcmp(d.drive, "bored")) ch_set_idle_interval(3, 6);   /* restored on the next scene */
    } else {
        ch_set_idle_interval(9, 22);
    }
}

/* ------------------------------------------------------------------ overlays */

/** A small heart or an anger mark (cartoon "veins") drawn into the frame at (cx, cy). Returns its box. */
static r3d_box_t draw_mark(int kind, int cx, int cy, float s)
{
    r3d_box_t b = { cx - 14, cy - 14, cx + 14, cy + 14 };
    if (b.x1 < 0) b.x1 = 0;
    if (b.y1 < 0) b.y1 = 0;
    if (b.x2 > W - 1) b.x2 = W - 1;
    if (b.y2 > H - 1) b.y2 = H - 1;
    if (s < 0.05f) return b;
    const uint16_t pink = lv_color_to_u16(lv_color_hex(0xFF4F7B)), red = lv_color_to_u16(lv_color_hex(0xE11D48));
    const float r = 11.0f * s;
    for (int y = b.y1; y <= b.y2; y++) {
        for (int x = b.x1; x <= b.x2; x++) {
            float u = (x - cx) / r, v = -(y - cy) / r;
            bool in;
            if (kind == OV_HEART) {
                float a = u * u + v * v - 0.6f;
                in = a * a * a - u * u * v * v * v < 0;
            } else {                                     /* anger: four bent strokes around a gap */
                float au = fabsf(u), av = fabsf(v);
                in = ((au > 0.25f && au < 0.85f && fabsf(av - 0.35f) < 0.13f) ||
                      (av > 0.25f && av < 0.85f && fabsf(au - 0.35f) < 0.13f));
            }
            if (in) s_px[y * W + x] = kind == OV_HEART ? pink : red;
        }
    }
    return b;
}

/* Overlay places were set for the 200 px sheep: shrink them towards the centre with him. */
static int ox(float x) { return (int)(W / 2 + (x - W / 2) * SHEEP_SIZE); }
static int oy(float y) { return (int)(H / 2 + (y - H / 2) * SHEEP_SIZE); }

static void update_overlays(const ch_pose_t *p, float t, r3d_box_t *extra)
{
    int ov = (int)p->v[CH_OVERLAY];
    extra->x1 = 0; extra->y1 = 0; extra->x2 = -1; extra->y2 = -1;

    /* Zzz rising next to his head */
    float zvis = ov == OV_ZZZ ? 1.0f : 0.0f;
    for (int i = 0; i < 3; i++) {
        float ph = fmodf(t / 2.4f + i / 3.0f, 1.0f);
        lv_obj_set_pos(s_z[i], ox(160 + ph * 24 + 4 * sinf(ph * 9 + i)), oy(70 - ph * 50));
        lv_obj_set_style_opa(s_z[i], (lv_opa_t)(255 * zvis * sinf(ph * PI)), 0);
    }

    /* "?" "!" and a music note as text; they pop in with a little bounce */
    static int last = -1;
    static float since = 0;
    if (ov != last) { last = ov; since = t; }
    float pop = fminf(1.0f, (t - since) / 0.25f);
    float bounce = 1.0f + 0.3f * sinf(pop * PI);
    const char *txt = NULL;
    uint32_t col = 0xFFFFFF;
    if (ov == OV_QUESTION) { txt = "?"; col = 0xFDE047; }
    else if (ov == OV_EXCLAIM) { txt = "!"; col = 0xFB923C; }
    else if (ov == OV_NOTE) { txt = LV_SYMBOL_AUDIO; col = 0x93C5FD; }
    if (txt) {
        if (strcmp(lv_label_get_text(s_mark), txt)) lv_label_set_text(s_mark, txt);
        lv_obj_set_style_text_color(s_mark, lv_color_hex(col), 0);
        int dy = ov == OV_NOTE ? (int)(6 * sinf(t * 4)) : 0;
        lv_obj_set_pos(s_mark, ox(172), oy(40 - 8 * (bounce - 1) + dy));
        lv_obj_set_style_opa(s_mark, (lv_opa_t)(255 * pop), 0);
    } else {
        lv_obj_set_style_opa(s_mark, 0, 0);
    }

    /* heart and anger mark: drawn into the frame */
    if (ov == OV_HEART || ov == OV_ANGER) {
        float pulse = ov == OV_HEART ? 1.0f + 0.12f * sinf(t * 9) : 1.0f + 0.15f * fabsf(sinf(t * 6));
        *extra = draw_mark(ov, ox(180), oy(52), SHEEP_SIZE * pop * pulse);
    }
}

/* ------------------------------------------------------------------ frame */

static void clear_box(const r3d_box_t *b)
{
    if (b->x2 < b->x1) return;
    int n = b->x2 - b->x1 + 1;
    for (int y = b->y1; y <= b->y2; y++) {
        uint16_t *row = s_px + y * W + b->x1;
        for (int x = 0; x < n; x++) row[x] = s_bg;
        memset(s_zb + y * W + b->x1, 0, n * 2);
    }
}

static void box_union(r3d_box_t *a, const r3d_box_t *b)
{
    if (b->x2 < b->x1) return;
    if (a->x2 < a->x1) { *a = *b; return; }
    if (b->x1 < a->x1) a->x1 = b->x1;
    if (b->y1 < a->y1) a->y1 = b->y1;
    if (b->x2 > a->x2) a->x2 = b->x2;
    if (b->y2 > a->y2) a->y2 = b->y2;
}

static void frame_cb(lv_timer_t *tm)
{
    (void)tm;
    uint32_t now = lv_tick_get();
    float dt = (now - s_last_ms) / 1000.0f;
    s_last_ms = now;
    if (dt > 0.25f) dt = 0.25f;                        /* real time even when a frame is late (0.1 played him slow) */
    float t = (now - s_t0) / 1000.0f;

    uint32_t t0 = micros();
    ch_tick(dt);
    const ch_pose_t *p = ch_pose();
    sheep_model_apply(p);
    uint32_t t1 = micros();

    r3d_camera_t cam;
    sheep_model_camera(0, t, &cam);
    r3d_box_t box;
    r3d_transform(&cam, &box);
    uint32_t t2 = micros();

    /* clear and redraw only where he was or is (and last frame's marks) */
    static r3d_box_t prev_mark = { 0, 0, -1, -1 };
    r3d_box_t dirty = s_prev;
    box_union(&dirty, &box);
    box_union(&dirty, &prev_mark);
    clear_box(&dirty);
    r3d_raster(s_px, s_zb);
    r3d_box_t mark;
    update_overlays(p, t, &mark);
    box_union(&dirty, &mark);
    prev_mark = mark;
    s_render_us += micros() - t0;
    s_pose_us += t1 - t0;
    s_xf_us += t2 - t1;

    if (dirty.x2 >= dirty.x1) {
        lv_area_t a = { dirty.x1, dirty.y1, dirty.x2, dirty.y2 };
        lv_obj_invalidate_area(s_canvas, &a);
    }
    s_prev = box;

    /* speed, in the serial log every 10 s (nothing on screen but him) */
    s_frames++;
    uint32_t el = now - s_fps_t0;
    if (el >= 10000) {
        char drv[40];
        ch_describe_drives(drv, sizeof(drv));
        unsigned long n = s_frames ? s_frames : 1;
        log_i("[sheep] %lu fps, %lu us/frame (pose %lu, transform %lu, raster %lu), %s",
              (unsigned long)(s_frames * 1000 / el), s_render_us / n, s_pose_us / n, s_xf_us / n,
              (s_render_us - s_pose_us - s_xf_us) / n, drv);
        s_fps_t0 = now;
        s_frames = 0;
        s_render_us = s_pose_us = s_xf_us = 0;
    }
}

/* ------------------------------------------------------------------ touch */

static void touch_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    uint32_t now = lv_tick_get();
    static uint32_t down_ms = 0;
    static int moved = 0;
    if (code == LV_EVENT_PRESSED) {
        down_ms = now;
        moved = 0;
    } else if (code == LV_EVENT_PRESSING) {
        lv_point_t v;
        lv_indev_get_vect(lv_indev_active(), &v);
        moved += abs(v.x) + abs(v.y);                       /* a swipe is not a tap (no turning: he always faces you) */
    } else {
        if (code == LV_EVENT_RELEASED && moved < 10 && now - down_ms < 400) {
            /* a tap: he feels it; then to the phone ("listen to me"), or with no phone the next test scene */
            ch_tap();
            if (!(s_tap_cb && s_tap_cb())) demo_next();
        }
    }
}

/* ----------------------------------------------------------------- public */

lv_obj_t *sheep_init(void)
{
    s_bg = lv_color_to_u16(lv_color_hex(BG_HEX));

    s_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_scr, lv_color_hex(BG_HEX), 0);
    lv_obj_set_style_bg_opa(s_scr, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(s_scr, 0, 0);
    lv_obj_remove_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_scr, LV_OBJ_FLAG_GESTURE_BUBBLE);

    const size_t bytes = W * H * 2;
    s_px = (uint16_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    /* the z-buffer is read and written for every pixel: internal RAM if there is room, else PSRAM */
    s_zb = (uint16_t *)heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_zb) s_zb = (uint16_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    bool ok = s_px && s_zb && sheep_model_build(W, H);
    log_i("[sheep] z-buffer in %s RAM; internal free %u (largest %u), PSRAM free %u of %u",
          esp_ptr_external_ram(s_zb) ? "external" : "internal",
          (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
          (unsigned)ESP.getFreePsram(), (unsigned)ESP.getPsramSize());
    if (!ok) Serial.println("[sheep] out of memory");
    ch_init();

    s_canvas = lv_canvas_create(s_scr);
    if (s_px) {
        for (int i = 0; i < W * H; i++) s_px[i] = s_bg;
        memset(s_zb, 0, bytes);
        lv_draw_buf_init(&s_dbuf, W, H, LV_COLOR_FORMAT_RGB565, W * 2, s_px, bytes);
        lv_canvas_set_draw_buf(s_canvas, &s_dbuf);
    }
    lv_obj_set_pos(s_canvas, 0, 0);
    lv_obj_remove_flag(s_canvas, LV_OBJ_FLAG_CLICKABLE);     /* the screen takes the tap */

    lv_obj_add_event_cb(s_scr, touch_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_scr, touch_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_scr, touch_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_scr, touch_cb, LV_EVENT_PRESS_LOST, NULL);

    static const lv_font_t *zf[3] = { &lv_font_montserrat_14, &lv_font_montserrat_18, &lv_font_montserrat_22 };
    for (int i = 0; i < 3; i++) {
        s_z[i] = lv_label_create(s_scr);
        lv_label_set_text(s_z[i], i == 0 ? "z" : "Z");
        lv_obj_set_style_text_font(s_z[i], zf[i], 0);
        lv_obj_set_style_text_color(s_z[i], lv_color_hex(0xBFDBFE), 0);
        lv_obj_set_style_opa(s_z[i], 0, 0);
    }
    s_mark = lv_label_create(s_scr);
    lv_obj_set_style_text_font(s_mark, &lv_font_montserrat_22, 0);
    lv_label_set_text(s_mark, "");
    lv_obj_set_style_opa(s_mark, 0, 0);

    s_timer = lv_timer_create(frame_cb, FRAME_MS, NULL);
    lv_timer_pause(s_timer);
    if (!ok) s_px = NULL;
    return s_scr;
}

void sheep_start(void)
{
    s_t0 = s_last_ms = s_fps_t0 = lv_tick_get();
    s_frames = 0;
    s_render_us = s_pose_us = s_xf_us = 0;
    if (s_timer && s_px) lv_timer_resume(s_timer);
}

void sheep_stop(void)
{
    if (s_timer) lv_timer_pause(s_timer);
}

void sheep_set_state(int state)
{
    if (state < 0 || state >= SHEEP_STATE_COUNT) return;
    ch_set_state(TO_CH[state]);
}

int sheep_get_state(void)
{
    return from_ch(ch_state());
}

void sheep_set_mood(int mood)
{
    switch (mood) {
    case SHEEP_MOOD_HAPPY:     ch_set_emotion(EMO_HAPPY, 0.7f); break;
    case SHEEP_MOOD_SLEEPY:    ch_set_emotion(EMO_SLEEPY, 0.7f); break;
    case SHEEP_MOOD_SURPRISED: ch_set_emotion(EMO_EXCITED, 0.6f); ch_react(RE_SURPRISE); break;
    case SHEEP_MOOD_NEUTRAL:   ch_set_emotion(EMO_CALM, 0); break;
    default: break;
    }
}

bool sheep_emotion(const char *name, float intensity)
{
    int e = name ? find_emotion(name) : -1;
    if (e < 0) return false;
    ch_set_emotion((ch_emotion_t)e, intensity);
    return true;
}

bool sheep_feel(const char *name) { return name && ch_feel(name); }

bool sheep_action(const char *name)
{
    int a = name ? find_action(name) : -1;
    if (a < 0) return false;
    ch_action((ch_action_t)a);
    return true;
}

bool sheep_request(const char *name)
{
    int a = name ? find_action(name) : -1;
    if (a < 0) return false;
    ch_request((ch_action_t)a);
    return true;
}

void sheep_set_clock(float hour) { ch_set_clock(hour); }

void sheep_cake(void) { ch_cake(); }
void sheep_cake_story(void) { ch_cake_story(); }

void sheep_alone_deeds(char *buf, size_t len)
{
    const char *d[6];
    int n = ch_alone_deeds(d, 6);
    size_t k = 0;
    buf[0] = 0;
    for (int i = 0; i < n && k + 1 < len; i++)
        k += snprintf(buf + k, len - k, "%s%s", i ? "," : "", d[i]);
}

const char *sheep_status(float drives[5])
{
    for (int i = 0; i < DR_COUNT && i < 5; i++) drives[i] = ch_drive((ch_drive_t)i);
    return ch_state_name(ch_state());
}

const char *sheep_poll_event(void)
{
    ch_event_t e = ch_poll_event();
    return e == EV_NONE ? NULL : ch_event_name(e);
}

bool sheep_react(const char *name)
{
    int r = name ? find_react(name) : -1;
    if (r < 0) return false;
    ch_react((ch_react_t)r);
    return true;
}

void sheep_nod(void) { ch_nod(); }
void sheep_hear(float level) { ch_hear(level); }
void sheep_heard(void) { ch_heard(); }

bool sheep_cue(const char *name)
{
    for (int c = 0; name && c < CUE_COUNT; c++)
        if (!strcmp(name, ch_cue_name((ch_cue_t)c))) { ch_cue((ch_cue_t)c); return true; }
    return false;
}
void sheep_word(float loud) { ch_word(loud); }
void sheep_loud(float level) { ch_loud(level); }

void sheep_viseme(char v, float size)
{
    ch_viseme_t k = VIS_REST;
    switch (v) {
    case 'a': k = VIS_A; break;
    case 'o': k = VIS_O; break;
    case 'e': case 'i': k = VIS_E; break;
    case 'u': case 'v': k = VIS_U; break;
    default: size = 0; break;
    }
    ch_viseme(k, size);
}

void sheep_set_link(bool connected)
{
    (void)connected;                                    /* nothing on screen but him */
}

void sheep_set_tap_handler(sheep_tap_cb_t cb)
{
    s_tap_cb = cb;
}
