/*
 * PC preview of the character: the same renderer, model glue and character core as the board,
 * writing PPM frames. tools/preview/gif.py turns them into a labelled GIF.
 *
 *   preview <out_dir> <seconds> <fps> [t:event ...]
 *
 * events (t in seconds):  state=idle|listen|think|talk   ear=<0..1> (the child's voice, held; ear=0 stops)
 *                         cue=<happy|funny|sad|scary|food|wow|question> (what the child talks about)   heard
 *                           feel=<calm|happy|laughing|...> (the agent's list)
 *                         emo=<name>[:<intensity>]
 *                         act=<clip name>   react=drool|scared|giggle|worried|question|surprise|love
 *                         word[:loud]   loud=<0..1>   vis=a|o|e|u[:size]   nod   tap   idle=<min>:<max>   yaw=<radians>
 *                         req=<clip name> (asked to: lazy sigh first)   drive=<sleepy|hungry|bored|fear|joy>:<v>
 *                         clock=<hour>   face=<eye>.<brow>.<mouth> (forced face pictures, -1 = auto)
 *                         cake (a cake falls from the sky: the board's button)
 *                         look=<x>,<y>,<zoom>[,<pitch>] (aim the camera, model units; pitch < 0 looks up from below)
 *                         set=<channel>:<value> (hold a pose channel, pose.h numbering; set=<channel> frees it)
 * PREVIEW_NOFRAMES=1: no images, only the log (long simulations of his day).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "render3d.h"
#include "sheep_model.h"
#include "character/character.h"
#include "character/clips.h"

#define W 240
#define H 240

static uint16_t s_px[W * H], s_zb[W * H];
static float s_yaw = 0, s_zoom = 1, s_ty = -1, s_tx = 0, s_pitch = NAN;
static float s_set[CH_COUNT];                       /* set=<channel>:<value> holds a pose channel (NAN = free) */

static int find_state(const char *n)
{
    for (int i = 0; i < ST_COUNT; i++) if (!strcmp(n, ch_state_name((ch_state_t)i))) return i;
    return -1;
}
static int find_emotion(const char *n)
{
    for (int i = 0; i < EMO_COUNT; i++) if (!strcmp(n, ch_emotion_name((ch_emotion_t)i))) return i;
    return -1;
}
static int find_action(const char *n)
{
    for (int i = 1; i < ACT_COUNT; i++) if (!strcmp(n, ch_action_name((ch_action_t)i))) return i;
    return -1;
}
static const char *REACT_NAMES[RE_COUNT] = { "drool", "scared", "giggle", "worried", "question", "surprise", "love" };
static int find_react(const char *n)
{
    for (int i = 0; i < RE_COUNT; i++) if (!strcmp(n, REACT_NAMES[i])) return i;
    return -1;
}

static float s_ear = 0;                 /* the child's voice level (ear=), fed every frame */

static void run_event(const char *ev)
{
    char buf[128];
    snprintf(buf, sizeof(buf), "%s", ev);
    char *eq = strchr(buf, '=');
    char *arg = NULL, *arg2 = NULL;
    if (eq) { *eq = 0; arg = eq + 1; char *c = strchr(arg, ':'); if (c) { *c = 0; arg2 = c + 1; } }
    else { char *c = strchr(buf, ':'); if (c) { *c = 0; arg2 = c + 1; } }
    const char *cmd = buf;
    if (!strcmp(cmd, "loud") && arg) { ch_loud((float)atof(arg)); return; }
    if (!strcmp(cmd, "ear") && arg) { s_ear = (float)atof(arg); return; }      /* held until ear=0 */
    if (!strcmp(cmd, "heard")) { ch_heard(); return; }
    if (!strcmp(cmd, "cue") && arg) {
        for (int c = 0; c < CUE_COUNT; c++) if (!strcmp(arg, ch_cue_name((ch_cue_t)c))) { ch_cue((ch_cue_t)c); return; }
        fprintf(stderr, "unknown cue %s\n", arg);
        return;
    }
    if (!strcmp(cmd, "state") && arg) { int s = find_state(arg); if (s >= 0) ch_set_state((ch_state_t)s); else fprintf(stderr, "unknown state %s\n", arg); }
    else if (!strcmp(cmd, "feel") && arg) { if (!ch_feel(arg)) fprintf(stderr, "unknown feeling %s\n", arg); }
    else if (!strcmp(cmd, "emo") && arg) { int e = find_emotion(arg); if (e >= 0) ch_set_emotion((ch_emotion_t)e, arg2 ? atof(arg2) : 0.8f); else fprintf(stderr, "unknown emotion %s\n", arg); }
    else if (!strcmp(cmd, "act") && arg) { int a = find_action(arg); if (a >= 0) ch_action((ch_action_t)a); else fprintf(stderr, "unknown action %s\n", arg); }
    else if (!strcmp(cmd, "react") && arg) { int r = find_react(arg); if (r >= 0) ch_react((ch_react_t)r); else fprintf(stderr, "unknown reaction %s\n", arg); }
    else if (!strcmp(cmd, "word")) ch_word(arg2 ? atof(arg2) : -1);
    else if (!strcmp(cmd, "vis") && arg) {
        ch_viseme_t v = VIS_A;
        if (*arg == 'o') v = VIS_O; else if (*arg == 'e') v = VIS_E; else if (*arg == 'u') v = VIS_U;
        ch_viseme(v, arg2 ? atof(arg2) : 0.8f);
    }
    else if (!strcmp(cmd, "req") && arg) { int a = find_action(arg); if (a >= 0) ch_request((ch_action_t)a); else fprintf(stderr, "unknown action %s\n", arg); }
    else if (!strcmp(cmd, "drive") && arg) {
        int d = -1;
        for (int i = 0; i < DR_COUNT; i++) if (!strcmp(arg, ch_drive_name((ch_drive_t)i))) d = i;
        if (d >= 0) ch_set_drive((ch_drive_t)d, arg2 ? atof(arg2) : 1); else fprintf(stderr, "unknown drive %s\n", arg);
    }
    else if (!strcmp(cmd, "clock") && arg) ch_set_clock(atof(arg));
    else if (!strcmp(cmd, "nod")) ch_nod();
    else if (!strcmp(cmd, "tap")) ch_tap();
    else if (!strcmp(cmd, "cake")) ch_cake();
    else if (!strcmp(cmd, "cakestory")) ch_cake_story();
    else if (!strcmp(cmd, "face") && arg) {          /* face=<eye>.<brow>.<mouth> (sheep_model.h FACE_*), -1 = auto */
        int e = -1, b = -1, m = -1;
        sscanf(arg, "%d.%d.%d", &e, &b, &m);
        sheep_model_force_face(e, b, m);
    }
    else if (!strcmp(cmd, "idle") && arg) ch_set_idle_interval(atof(arg), arg2 ? atof(arg2) : atof(arg));
    else if (!strcmp(cmd, "set") && arg) { int c = atoi(arg); if (c >= 0 && c < CH_COUNT) s_set[c] = arg2 ? atof(arg2) : NAN; }
    else if (!strcmp(cmd, "yaw") && arg) s_yaw = atof(arg);
    else if (!strcmp(cmd, "look") && arg) { s_tx = 0; s_ty = -1; s_zoom = 1; s_pitch = NAN; sscanf(arg, "%f,%f,%f,%f", &s_tx, &s_ty, &s_zoom, &s_pitch); }
    else if (!strcmp(cmd, "cam") && arg) { s_zoom = atof(arg); s_ty = arg2 ? atof(arg2) : -1; }
    else fprintf(stderr, "unknown event %s\n", ev);
}

static void to_rgb888(const uint16_t *px, unsigned char *rgb, int n)
{
    for (int i = 0; i < n; i++) {
        uint16_t c = px[i];
        rgb[i * 3 + 0] = (unsigned char)(((c >> 11) & 31) * 255 / 31);
        rgb[i * 3 + 1] = (unsigned char)(((c >> 5) & 63) * 255 / 63);
        rgb[i * 3 + 2] = (unsigned char)((c & 31) * 255 / 31);
    }
}

static void write_ppm(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    unsigned char row[W * 3];
    for (int y = 0; y < H; y++) {
        to_rgb888(&s_px[y * W], row, W);
        fwrite(row, 1, sizeof(row), f);
    }
    fclose(f);
}

/** One frame of his life: tick, held channels (set=), pose -> model. */
static const ch_pose_t *step(float dt)
{
    static ch_pose_t held;
    if (s_ear > 0) ch_hear(s_ear);
    ch_tick(dt);
    held = *ch_pose();
    for (int i = 0; i < CH_COUNT; i++) if (!isnan(s_set[i])) held.v[i] = s_set[i];
    sheep_model_apply(&held);
    return &held;
}

/** Draw the posed model into s_px. */
static void draw(float t, float yaw, uint16_t bg)
{
    r3d_camera_t cam;
    sheep_model_camera(s_yaw + yaw, t, &cam);
    cam.focal *= s_zoom;
    if (s_ty >= 0) cam.target[1] = s_ty;
    cam.target[0] = s_tx;
    if (!isnan(s_pitch)) cam.pitch = s_pitch;
    r3d_box_t box;
    r3d_transform(&cam, &box);
    for (int i = 0; i < W * H; i++) { s_px[i] = bg; s_zb[i] = 0; }
    r3d_raster(s_px, s_zb);
}

static int init(void)
{
    for (int i = 0; i < CH_COUNT; i++) s_set[i] = NAN;
    if (!sheep_model_build(W, H)) return 0;
    ch_init();
    return 1;
}

#ifdef PREVIEW_LIB
/* ------------------------------------------------------------------ libsheep.so: the live window (tools/sim)
 * The same events as on the command line, one frame at a time, as RGB888 for the window. */
extern "C" {
int sim_init(void) { return init(); }

void sim_event(const char *ev) { run_event(ev); }

/** Advance dt seconds and draw; rgb = W*H*3 bytes. Returns "state/emotion [face]". */
const char *sim_step(float dt, float t, float yaw, unsigned char *rgb)
{
    static char desc[96];
    step(dt);
    draw(t, yaw, 0);
    to_rgb888(s_px, rgb, W * H);
    ch_describe(desc, sizeof(desc));
    return desc;
}

/** What he did by himself lately, comma-separated, newest first (ch_alone_deeds). */
const char *sim_alone_deeds(void)
{
    static char buf[128];
    const char *d[6];
    int n = ch_alone_deeds(d, 6);
    size_t k = 0;
    buf[0] = 0;
    for (int i = 0; i < n; i++) k += snprintf(buf + k, sizeof(buf) - k, "%s%s", i ? "," : "", d[i]);
    return buf;
}

/** Things he did by himself (bored, hungry, hello...), NULL when none. */
const char *sim_poll_event(void)
{
    ch_event_t e = ch_poll_event();
    return e == EV_NONE ? NULL : ch_event_name(e);
}

/** Names, comma-separated: kind 0 states, 1 emotions, 2 actions (clips), 3 reactions, 4 feelings (the agent's list). */
const char *sim_names(int kind)
{
    static char buf[2048];
    buf[0] = 0;
    if (kind == 4) {
        for (int i = 0; ch_feel_name(i); i++)
            snprintf(buf + strlen(buf), sizeof(buf) - strlen(buf), "%s%s", i ? "," : "", ch_feel_name(i));
        return buf;
    }
    const int n = kind == 0 ? (int)ST_COUNT : kind == 1 ? (int)EMO_COUNT : kind == 2 ? (int)ACT_COUNT : (int)RE_COUNT;
    for (int i = kind == 2 ? 1 : 0; i < n; i++) {
        const char *nm = kind == 0 ? ch_state_name((ch_state_t)i) : kind == 1 ? ch_emotion_name((ch_emotion_t)i)
                       : kind == 2 ? ch_action_name((ch_action_t)i) : REACT_NAMES[i];
        snprintf(buf + strlen(buf), sizeof(buf) - strlen(buf), "%s%s", buf[0] ? "," : "", nm);
    }
    return buf;
}

/** His drives (ch_drive_t order) into out[max]; returns how many. */
/** Where his palms are (left xyz, right xyz), as of the last frame. */
void sim_hands(float *out) { sheep_model_hands(out); }
void sim_points(float *out) { sheep_model_debug_points(out); }
void sim_rim(float *out) { sheep_model_rim(out); }

/** One channel of the final pose (tests: how open the mouth is, which face pictures). */
float sim_channel(int ch) { return (ch >= 0 && ch < CH_COUNT) ? ch_pose()->v[ch] : 0; }

int sim_drives(float *out, int max)
{
    int n = DR_COUNT < max ? DR_COUNT : max;
    for (int i = 0; i < n; i++) out[i] = ch_drive((ch_drive_t)i);
    return n;
}
}
#else
int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "usage: preview <out_dir> <seconds> <fps> [t:event ...]\n"); return 2; }
    const char *out = argv[1];
    float seconds = atof(argv[2]);
    int fps = atoi(argv[3]);
    const bool frames_on = !getenv("PREVIEW_NOFRAMES");
    struct { float t; const char *ev; int done; } events[64];
    int nev = 0;
    for (int i = 4; i < argc && nev < 64; i++) {
        const char *c = strchr(argv[i], ':');
        if (!c) { fprintf(stderr, "event needs t:  %s\n", argv[i]); return 2; }
        events[nev].t = atof(argv[i]);
        events[nev].ev = c + 1;
        events[nev].done = 0;
        nev++;
    }

    if (!init()) { fprintf(stderr, "model build failed\n"); return 1; }

    char logpath[512];
    snprintf(logpath, sizeof(logpath), "%s/log.txt", out);
    FILE *log = fopen(logpath, "w");
    if (!log) { perror(logpath); return 1; }

    const float dt = 1.0f / fps;
    int frames = (int)(seconds * fps);
    const uint16_t bg = getenv("PREVIEW_BG") ? (uint16_t)strtol(getenv("PREVIEW_BG"), NULL, 16) : 0x0000;   /* e.g. 07E0: holes show green */
    for (int fr = 0; fr < frames; fr++) {
        float t = fr * dt;
        for (int i = 0; i < nev; i++) if (!events[i].done && t >= events[i].t) { events[i].done = 1; run_event(events[i].ev); }
        const ch_pose_t *p = step(dt);
        char path[512], desc[96], drv[48];
        if (frames_on) {
            draw(t, 0, bg);
            snprintf(path, sizeof(path), "%s/f%05d.ppm", out, fr);
            write_ppm(path);
        }
        ch_describe(desc, sizeof(desc));
        ch_describe_drives(drv, sizeof(drv));
        for (ch_event_t e; (e = ch_poll_event()) != EV_NONE;) fprintf(log, "%d %.2f EVENT %s\n", fr, t, ch_event_name(e));
        static const char *ovn[OV_COUNT] = { "", "Zzz", "?", "!", "<3", "~", "#", "sweat" };
        int ov = (int)p->v[CH_OVERLAY];
        fprintf(log, "%d %.2f %s|%s|%s lid=%.2f mouth=%.2f drool=%.2f\n", fr, t, desc, ov > 0 && ov < OV_COUNT ? ovn[ov] : "",
                drv, 0.5f * (p->v[CH_LID_L] + p->v[CH_LID_R]), p->v[CH_MOUTH], p->v[CH_DROOL]);
    }
    fclose(log);
    printf("%d frames -> %s\n", frames, out);
    return 0;
}
#endif
