#include "character.h"
#include "clips.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define TWO_PI_F 6.28318530718f

/* ------------------------------------------------------------------ pose ops */

void ch_pose_reset(ch_pose_t *p)
{
    memset(p, 0, sizeof(*p));
    p->v[CH_SX] = p->v[CH_SY] = p->v[CH_SZ] = 1;
}

void ch_pose_blend(ch_pose_t *dst, const ch_pose_t *src, const uint8_t *mask, float w)
{
    for (int i = 0; i < CH_COUNT; i++) {
        if (mask && !mask[i]) continue;
        if (i == CH_MOUTH_KIND || i == CH_OVERLAY) { if (w >= 0.5f) dst->v[i] = src->v[i]; continue; }
        dst->v[i] = dst->v[i] * (1 - w) + src->v[i] * w;
    }
}

/* ------------------------------------------------------------------ state */

#define BASE_FADE_S     0.45f       /* crossfade between base loops */
#define ACT_FADE_S      0.15f       /* action clips fade in / out */
#define HAPPY_BOUNCE_S  2.0f        /* after a happy reply */
#define EMO_DECAY_S     45.0f       /* an emotion fades over this long */

/* drives (see character.h); rates are per second, tuned so a quiet room puts him to sleep in ~4 min */
#define SLEEPY_AWAKE_S  1200.0f     /* awake and busy: empty -> full this long */
#define SLEEPY_ALONE_X  4.0f        /* ...this much faster when idle and alone */
#define ALONE_DROWSY_S  45.0f       /* alone this long counts as "alone" */
#define SLEEP_AT        0.9f        /* sleepy this much (and alone): yawns and falls asleep */
#define NAP_S           240.0f      /* asleep: full -> empty this long (daytime) */
#define WAKE_AT         0.12f       /* rested: wakes up by himself */
#define GRUMPY_AT       0.35f       /* woken up while sleepier than this: grumpy */
#define HUNGRY_S        1800.0f     /* empty -> starving */
#define BORED_S         240.0f      /* alone and awake: not bored -> very bored */
#define FEAR_CALM_S     25.0f
#define JOY_FADE_S      600.0f
#define CALL_BORED_GAP  480.0f      /* at most one "come play with me" every 8 min */
#define CALL_HUNGRY_GAP 600.0f
#define HELLO_AFTER_S   300.0f      /* the child back after this long: a happy hello */

static struct {
    float t;
    ch_state_t   state;
    ch_emotion_t emo;
    float        inten;
    float        alone;             /* seconds since the last event */
    float        dr[DR_COUNT];      /* drives 0..1 */
    float        hour;              /* local time when set (-1 = unknown), advanced with t */
    float        hour_t;            /* S.t when the hour was set */
    float        last_call_bored, last_call_hungry;
    int          sleep_pending;     /* yawning before falling asleep */
    ch_action_t  queue[2];          /* scenes to play after the current one */
    int          nq;
    uint8_t      ev[8];             /* events for the phone (ring) */
    int          ev_head, ev_n;
    float        happy_until;       /* ST_HAPPY ends then (0 = not set) */

    const ch_clip_t *base, *base_prev;
    float base_t, base_prev_t, base_fade;

    const ch_clip_t *act;
    ch_action_t act_id;
    float act_t, act_w;
    int   act_ending;

    /* procedural */
    float breath;                   /* phase 0..1 */
    float blink_t, next_blink;
    float gaze_x, gaze_y, gaze_tx, gaze_ty, next_gaze;
    float lip, lip_kind;            /* mouth from the voice: 0..1 and a ch_viseme_t */
    float last_voice, next_syll, loud;
    float emph;                     /* head pop on a stressed word */
    float nod_t;
    float next_idle, idle_min, idle_max;
    float head_z_prev, ear_x[2], ear_v[2];
    uint32_t rng;

    ch_pose_t out;
} S;

static float rnd(void)
{
    S.rng = S.rng * 1664525u + 1013904223u;
    return (S.rng >> 8) / 16777216.0f;
}

static float frand(float a, float b) { return a + (b - a) * rnd(); }
static float clamp01(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }

static void set_base(const ch_clip_t *c)
{
    if (c == S.base) return;
    S.base_prev = S.base;
    S.base_prev_t = S.base_t;
    S.base = c;
    S.base_t = 0;
    S.base_fade = S.base_prev ? 0 : 1;
}

static void play(ch_action_t a)
{
    const ch_clip_t *c = ch_clip_action(a);
    if (!c) return;
    S.act = c;
    S.act_id = a;
    S.act_t = 0;
    S.act_w = 0;
    S.act_ending = 0;
}

static void bump(ch_drive_t d, float by) { S.dr[d] = clamp01(S.dr[d] + by); }

static void push_event(ch_event_t e)
{
    if (S.ev_n == (int)sizeof(S.ev)) { S.ev_head = (S.ev_head + 1) % (int)sizeof(S.ev); S.ev_n--; }   /* drop the oldest */
    S.ev[(S.ev_head + S.ev_n) % (int)sizeof(S.ev)] = (uint8_t)e;
    S.ev_n++;
}

/** Something happened with him: not alone, not bored, a little less drowsy. */
static void touch(void)
{
    S.alone = 0;
    S.dr[DR_BORED] *= 0.4f;
    bump(DR_SLEEPY, -0.02f);
}

/** Local hour now, or -1. */
static float hour_now(void)
{
    if (S.hour < 0) return -1;
    return fmodf(S.hour + (S.t - S.hour_t) / 3600.0f, 24.0f);
}

/** How much the time of day makes him sleepy: 1 at night, 0.6 after lunch, 0 otherwise or unknown. */
static float sleep_rhythm(void)
{
    float h = hour_now();
    if (h < 0) return 0;
    if (h >= 21.0f || h < 7.0f) return 1.0f;
    if (h >= 13.0f && h < 14.5f) return 0.6f;
    return 0;
}

/** Meal times (7-8, 11:30-12:30, 17:30-18:30): hunger grows faster. */
static int meal_time(void)
{
    float h = hour_now();
    return (h >= 7.0f && h < 8.0f) || (h >= 11.5f && h < 12.5f) || (h >= 17.5f && h < 18.5f);
}

/** Woken up (by the child or a noise). Grumpy when he was still sleepy. */
static void woken(void)
{
    if (S.dr[DR_SLEEPY] > GRUMPY_AT) {
        S.emo = EMO_ANGRY;
        S.inten = 0.45f;
        push_event(EV_WOKE_GRUMPY);
    } else {
        push_event(EV_WOKE);
    }
    bump(DR_SLEEPY, -0.25f);
    play(ACT_WAKE);
}

/* ------------------------------------------------------------------ events */

void ch_init(void)
{
    memset(&S, 0, sizeof(S));
    S.rng = 20261113u;
    S.state = ST_IDLE;
    S.emo = EMO_CALM;
    S.inten = 0;
    S.next_blink = 2.0f;
    S.next_gaze = 3.0f;
    S.idle_min = 9.0f;
    S.idle_max = 22.0f;
    S.next_idle = frand(S.idle_min, S.idle_max);
    S.dr[DR_SLEEPY] = 0.35f;                    /* he is 懒羊羊: never fully awake */
    S.dr[DR_HUNGRY] = 0.3f;
    S.dr[DR_JOY] = 0.3f;
    S.hour = -1;
    S.last_call_bored = S.last_call_hungry = -1000;
    set_base(ch_clip_base(ST_IDLE, EMO_CALM));
    ch_pose_reset(&S.out);
}

void ch_set_idle_interval(float min_s, float max_s)
{
    S.idle_min = min_s;
    S.idle_max = max_s;
    S.next_idle = S.t + frand(min_s, max_s);
}

void ch_set_state(ch_state_t s)
{
    if (s < 0 || s >= ST_COUNT) return;
    float was_alone = S.alone;
    touch();
    S.happy_until = 0;
    S.sleep_pending = 0;
    S.nq = 0;
    ch_state_t was = S.state;
    if (was == ST_SLEEP && s != ST_SLEEP) woken();
    else if (s == ST_LISTEN && was == ST_IDLE && was_alone > HELLO_AFTER_S) {
        S.emo = EMO_EXCITED;                             /* you're back! */
        S.inten = 0.6f;
        bump(DR_JOY, 0.3f);
        push_event(EV_HELLO);
    }
    if (s == ST_IDLE && was == ST_TALK && (S.emo == EMO_HAPPY || S.emo == EMO_EXCITED) && S.inten > 0.35f) {
        s = ST_HAPPY;                                    /* a happy reply ends in a little dance */
        S.happy_until = S.t + HAPPY_BOUNCE_S;
    }
    if (s == ST_LISTEN) {
        if (S.emo != EMO_EXCITED || was != ST_IDLE) S.inten *= 0.5f;   /* a new question: the old feeling fades */
        if (S.act && S.act_id != ACT_WAKE) S.act_ending = 1;
    }
    if (s == ST_SLEEP && was != ST_SLEEP) {
        push_event(EV_ASLEEP);
        if (S.dr[DR_SLEEPY] < 0.6f) S.dr[DR_SLEEPY] = 0.6f;   /* told to sleep ("晚安"): a real sleep, not a blink */
    }
    if (s == ST_THINK) {
        float r = rnd();
        if (r < 0.4f) play(ACT_SCRATCH_HEAD);
        /* else: just the think loop (looks up) */
    }
    if (s == ST_TALK && S.act && S.act_id != ACT_WAKE) S.act_ending = 1;
    S.state = s;
    set_base(ch_clip_base(s, S.emo));
    if (s == ST_IDLE) S.next_idle = S.t + frand(S.idle_min * 0.5f, S.idle_max * 0.6f);
}

ch_state_t ch_state(void) { return S.state; }

void ch_set_emotion(ch_emotion_t e, float intensity)
{
    if (e < 0 || e >= EMO_COUNT) return;
    touch();
    S.emo = e;
    S.inten = clamp01(intensity);
    float i = S.inten;
    /* Each feeling exists once: its level plays the body that goes with it (1 = 0.35, 2 = 0.65,
     * 3 = 0.95 from the phone). The agent picks an emotion; it never asks for these clips itself. */
    ch_action_t body = ACT_NONE;
    switch (e) {                                         /* feelings move the drives too */
    case EMO_SCARED:                                     /* 2-3: shivers */
        if (S.dr[DR_FEAR] < i) S.dr[DR_FEAR] = i;
        bump(DR_SLEEPY, -0.2f * i);
        body = i >= 0.5f ? ACT_SHIVER : ACT_NONE;
        break;
    case EMO_EXCITED:                                    /* = happy, very */
    case EMO_HAPPY:                                      /* 3: the giggle / belly laugh */
        bump(DR_JOY, 0.12f * i);
        if (e == EMO_EXCITED) bump(DR_SLEEPY, -0.15f * i);
        body = i >= 0.8f ? ACT_LAUGH : ACT_NONE;
        break;
    case EMO_ANGRY:                                      /* 3: stomps */
        bump(DR_SLEEPY, -0.1f * i);
        body = i >= 0.8f ? ACT_STOMP : ACT_NONE;
        break;
    case EMO_SHY:                                        /* 2-3: blushes, looks away */
        bump(DR_JOY, 0.12f * i);
        body = i >= 0.5f ? ACT_SHY : ACT_NONE;
        break;
    case EMO_SMUG:    bump(DR_JOY, 0.12f * i); break;
    case EMO_SAD:                                        /* 1: sighs, 3: cries */
        bump(DR_JOY, -0.2f * i);
        body = i >= 0.8f ? ACT_CRY : (i > 0.1f && i < 0.5f) ? ACT_SIGH : ACT_NONE;
        break;
    case EMO_SLEEPY:                                     /* 2-3: yawns */
        if (S.dr[DR_SLEEPY] < 0.5f * i + 0.3f) S.dr[DR_SLEEPY] = 0.5f * i + 0.3f;
        body = i >= 0.5f ? ACT_YAWN : ACT_NONE;
        break;
    default: break;
    }
    if (body != ACT_NONE && !S.act) play(body);
    if (S.state == ST_TALK) set_base(ch_clip_base(ST_TALK, e));
}

ch_emotion_t ch_emotion(void) { return S.emo; }
float ch_intensity(void) { return S.inten; }

/** Fed (cake!): less hungry, happier, and a little food-drowsy. */
static void fed(void)
{
    bump(DR_HUNGRY, -0.6f);
    bump(DR_JOY, 0.2f);
    bump(DR_SLEEPY, 0.1f);
}

void ch_action(ch_action_t a)
{
    touch();
    if (a == ACT_EAT) fed();
    S.nq = 0;
    play(a);
}

void ch_request(ch_action_t a)
{
    touch();
    if (S.state == ST_SLEEP) { S.state = ST_IDLE; set_base(ch_clip_base(ST_IDLE, S.emo)); woken(); }
    if (a == ACT_EAT) fed();                             /* food: never too lazy for that */
    int effort = a == ACT_JUMP || a == ACT_CHEER || a == ACT_STOMP || a == ACT_WAVE || a == ACT_STRETCH;
    float lazy = (S.dr[DR_SLEEPY] - 0.45f) * 1.6f - 0.4f * S.dr[DR_JOY];
    if (effort && S.dr[DR_FEAR] < 0.3f && !(S.act && S.act_id == ACT_WAKE) && rnd() < lazy) {
        play(ACT_SIGH);                                  /* "哎呀…好累呀" first */
        S.queue[0] = a;
        S.nq = 1;
    } else if (S.act && S.act_id == ACT_WAKE) {
        S.queue[0] = a;                                  /* let him wake up first */
        S.nq = 1;
    } else {
        S.nq = 0;
        play(a);
    }
}

bool ch_action_playing(void) { return S.act != NULL; }

void ch_react(ch_react_t r)
{
    touch();
    switch (r) {
    case RE_DROOL:                                       /* food words: wide awake at once, drooling */
        if (S.state == ST_SLEEP || S.dr[DR_SLEEPY] > 0.6f) push_event(EV_FOOD);
        if (S.state == ST_SLEEP) { S.state = ST_IDLE; set_base(ch_clip_base(ST_IDLE, S.emo)); }
        bump(DR_HUNGRY, 0.15f);
        bump(DR_SLEEPY, -0.35f);
        S.emo = EMO_EXCITED; S.inten = 0.7f;
        play(ACT_LICK);
        break;
    case RE_SCARED:                                      /* = scared, level 3 */
        bump(DR_SLEEPY, -0.4f);
        ch_set_emotion(EMO_SCARED, 0.9f);
        break;
    case RE_GIGGLE:   ch_set_emotion(EMO_HAPPY, 0.95f); break;   /* = happy, level 3 */
    case RE_WORRIED:  ch_set_emotion(EMO_SAD, 0.35f); break;      /* = sad, level 1 */
    case RE_QUESTION: play(ACT_SCRATCH_HEAD); break;
    case RE_SURPRISE: bump(DR_SLEEPY, -0.2f); play(ACT_STARTLE); break;
    case RE_LOVE:     bump(DR_JOY, 0.3f); ch_set_emotion(EMO_SHY, 0.95f); break;   /* = shy, level 3 */
    default: break;
    }
    if (S.state == ST_TALK) set_base(ch_clip_base(ST_TALK, S.emo));
}

void ch_viseme(ch_viseme_t v, float size)
{
    S.lip = clamp01(size);
    S.lip_kind = (float)v;
    S.last_voice = S.t;
}

void ch_word(float loud)
{
    float l = loud < 0 ? 0.6f : clamp01(loud);
    S.lip = 0.45f + 0.55f * l;
    S.last_voice = S.t;
    if (l > 0.7f) S.emph = 1;
}

void ch_loud(float level)
{
    S.loud = clamp01(level);
    S.last_voice = S.t;
}

void ch_nod(void)
{
    S.nod_t = S.t;
    touch();
}

void ch_tap(void)
{
    touch();
    bump(DR_JOY, 0.03f);
    if (S.state == ST_SLEEP) {
        S.state = ST_IDLE;
        S.sleep_pending = 0;
        set_base(ch_clip_base(ST_IDLE, S.emo));
        woken();
    } else if (!S.act) {
        S.nod_t = S.t;                                   /* tapped: a little "mm?" nod */
    }
}

float ch_alone_seconds(void) { return S.alone; }

/* ------------------------------------------------------------------ emotion presets */

/** Adds how a feeling shows on the face and posture, scaled by k (0..1). */
static void preset(ch_emotion_t e, float k, ch_pose_t *p)
{
    float *v = p->v;
    switch (e) {
    case EMO_HAPPY:
        v[CH_LID_L] -= 0.2f * k; v[CH_LID_R] -= 0.2f * k;
        v[CH_SMILE] += 0.8f * k; v[CH_BROW_UP] += 0.2f * k;
        v[CH_R(J_HEAD, 2)] += 0.05f * k;
        v[CH_R(J_EAR_L, 2)] += 0.3f * k; v[CH_R(J_EAR_R, 2)] -= 0.3f * k;
        break;
    case EMO_EXCITED:
        v[CH_LID_L] -= 0.3f * k; v[CH_LID_R] -= 0.3f * k;
        v[CH_WIDE] += 0.5f * k; v[CH_SMILE] += 1.0f * k; v[CH_BROW_UP] += 0.5f * k;
        v[CH_R(J_CHEST, 0)] -= 0.05f * k;
        v[CH_R(J_EAR_L, 2)] += 0.5f * k; v[CH_R(J_EAR_R, 2)] -= 0.5f * k;
        break;
    case EMO_ANGRY:
        v[CH_BROW_L] += 0.75f * k; v[CH_BROW_R] += 0.75f * k;
        v[CH_SMILE] -= 0.5f * k;
        v[CH_R(J_CHEST, 0)] += 0.1f * k;
        v[CH_R(J_EAR_L, 2)] -= 0.2f * k; v[CH_R(J_EAR_R, 2)] += 0.2f * k;
        break;
    case EMO_SCARED:
        v[CH_WIDE] += 0.9f * k; v[CH_BROW_L] -= 0.5f * k; v[CH_BROW_R] -= 0.5f * k;
        v[CH_SMILE] -= 0.3f * k; v[CH_SWEAT] += 0.7f * k; v[CH_TREMBLE] += 0.5f * k;
        v[CH_SY] -= 0.04f * k; v[CH_R(J_CHEST, 0)] += 0.08f * k;
        v[CH_R(J_EAR_L, 2)] -= 0.5f * k; v[CH_R(J_EAR_R, 2)] += 0.5f * k;
        break;
    case EMO_SAD:
        v[CH_BROW_L] -= 0.6f * k; v[CH_BROW_R] -= 0.6f * k;
        v[CH_LID_L] += 0.15f * k; v[CH_LID_R] += 0.15f * k;
        v[CH_SMILE] -= 0.8f * k; v[CH_TEAR] += 0.5f * k;
        v[CH_R(J_HEAD, 0)] += 0.15f * k; v[CH_R(J_CHEST, 0)] += 0.08f * k;
        v[CH_R(J_EAR_L, 2)] -= 0.6f * k; v[CH_R(J_EAR_R, 2)] += 0.6f * k;
        break;
    case EMO_SHY:
        v[CH_BLUSH] += 1.0f * k; v[CH_GAZE_X] += 0.6f * k;
        v[CH_SMILE] += 0.4f * k; v[CH_R(J_HEAD, 0)] += 0.08f * k;
        break;
    case EMO_SMUG:
        v[CH_LID_L] += 0.2f * k; v[CH_LID_R] += 0.2f * k;
        v[CH_SMILE] += 0.5f * k; v[CH_BROW_L] += 0.25f * k; v[CH_BROW_R] += 0.25f * k;
        v[CH_R(J_HEAD, 0)] -= 0.12f * k; v[CH_R(J_CHEST, 0)] -= 0.06f * k;
        break;
    case EMO_SLEEPY:
        v[CH_LID_L] += 0.35f * k; v[CH_LID_R] += 0.35f * k;
        v[CH_R(J_HEAD, 0)] += 0.12f * k; v[CH_R(J_CHEST, 0)] += 0.05f * k;
        v[CH_R(J_EAR_L, 2)] -= 0.4f * k; v[CH_R(J_EAR_R, 2)] += 0.4f * k;
        break;
    case EMO_CALM:
    default:
        break;
    }
}

/* ------------------------------------------------------------------ tick */

/** The drives move with time and with what he is doing. */
static void drives_tick(float dt)
{
    float *d = S.dr;
    const int asleep = S.state == ST_SLEEP;
    const int alone = S.state == ST_IDLE && S.alone > ALONE_DROWSY_S;
    const float night = sleep_rhythm();

    if (!asleep) {
        float rate = (1.0f + 2.0f * night) / SLEEPY_AWAKE_S;
        if (alone) rate *= SLEEPY_ALONE_X * (0.6f + 0.6f * d[DR_BORED]);   /* bored and alone: drowsy fast */
        if (S.state == ST_LISTEN || S.state == ST_TALK) rate = -0.5f / SLEEPY_AWAKE_S;  /* talking keeps him up */
        d[DR_SLEEPY] += rate * dt;
    } else {
        d[DR_SLEEPY] -= dt / (NAP_S * (1.0f + 5.0f * night));             /* at night he sleeps long */
    }
    d[DR_HUNGRY] += dt / HUNGRY_S * (meal_time() ? 2.0f : 1.0f) * (asleep ? 0.5f : 1.0f);
    if (S.state == ST_IDLE && !asleep && S.alone > 20.0f) d[DR_BORED] += dt / BORED_S;
    else if (S.state != ST_IDLE) d[DR_BORED] -= dt / 30.0f;
    d[DR_FEAR] -= dt / FEAR_CALM_S;
    d[DR_JOY] -= dt / JOY_FADE_S;
    for (int i = 0; i < DR_COUNT; i++) d[i] = clamp01(d[i]);
}

static void go_idle(void)
{
    S.state = ST_IDLE;
    set_base(ch_clip_base(ST_IDLE, S.emo));
    S.next_idle = S.t + frand(S.idle_min, S.idle_max);
}

/** An idle scene picked by how he feels right now. */
static void idle_scene(void)
{
    const float *d = S.dr;
    const float sl = d[DR_SLEEPY], hu = d[DR_HUNGRY], bo = d[DR_BORED], fe = d[DR_FEAR], jo = d[DR_JOY];
    struct { ch_action_t a; float w; } pick[14];
    int n = 0;
#define PICK(act, weight) do { pick[n].a = (act); pick[n++].w = (weight); } while (0)
    PICK(ACT_YAWN,         0.3f + 2.5f * sl);
    PICK(ACT_STRETCH,      0.2f + 0.8f * sl);
    PICK(ACT_LOOK_AROUND,  0.4f + 2.0f * bo);
    PICK(ACT_SIGH,         0.3f + 1.5f * bo);
    PICK(ACT_SCRATCH_HEAD, 0.4f);
    PICK(ACT_BELLY_RUB,    0.2f + 3.0f * hu);
    PICK(ACT_LICK,         0.2f + 2.0f * hu);
    PICK(ACT_EAT,          0.15f + 0.8f * hu);              /* daydreaming about cake (does not feed him) */
    PICK(ACT_HUM,          fe > 0.3f ? 0 : 0.2f + 1.5f * jo);
    PICK(ACT_SHIVER,       3.0f * fe);
    PICK(ACT_LAUGH,        jo > 0.6f ? 0.6f * jo : 0);
#undef PICK
    float sum = 0;
    for (int i = 0; i < n; i++) sum += pick[i].w;
    float r = rnd() * sum;
    for (int i = 0; i < n; i++) {
        r -= pick[i].w;
        if (r <= 0 || i == n - 1) { play(pick[i].a); break; }
    }
    /* bored: scenes come more often; sleepy: less */
    float k = 1.0f - 0.4f * bo + 0.3f * sl;
    S.next_idle = S.t + k * frand(S.idle_min, S.idle_max);
}

static void director(float dt)
{
    S.alone += dt;
    drives_tick(dt);
    const float *d = S.dr;

    /* feelings fade */
    if (S.inten > 0) {
        S.inten -= dt / EMO_DECAY_S;
        if (S.inten <= 0.05f) { S.inten = 0; if (S.emo != EMO_SLEEPY) S.emo = EMO_CALM; }
    }

    /* the next queued scene (after a lazy sigh, after waking up) */
    if (!S.act && S.nq > 0) {
        ch_action_t a = S.queue[0];
        S.queue[0] = S.queue[1];
        S.nq--;
        play(a);
    }

    if (S.state == ST_HAPPY && S.happy_until && S.t >= S.happy_until) {
        S.happy_until = 0;
        go_idle();
    }

    if (S.state == ST_SLEEP) {
        float night = sleep_rhythm();
        if (d[DR_SLEEPY] < WAKE_AT) {                     /* rested: wakes up, stretches */
            go_idle();
            play(ACT_STRETCH);
            S.queue[0] = ACT_YAWN; S.nq = 1;
            push_event(EV_WOKE);
        } else if (d[DR_HUNGRY] > 0.85f && night < 1.0f && S.t - S.last_call_hungry > CALL_HUNGRY_GAP) {   /* the belly wakes him */
            go_idle();
            S.emo = EMO_SAD; S.inten = 0.35f;
            play(ACT_WAKE);
            S.queue[0] = ACT_BELLY_RUB; S.nq = 1;
            S.last_call_hungry = S.t;
            push_event(EV_WOKE_HUNGRY);
        }
        return;
    }

    /* drowsy and alone: a big yawn, then he falls asleep where he is */
    if (S.state == ST_IDLE && !S.act && S.nq == 0) {
        if (S.sleep_pending) {
            S.sleep_pending = 0;
            S.state = ST_SLEEP;
            set_base(ch_clip_base(ST_SLEEP, S.emo));
            push_event(EV_ASLEEP);
            return;
        }
        if (d[DR_SLEEPY] >= SLEEP_AT && S.alone > 20.0f && d[DR_FEAR] < 0.3f) {
            play(ACT_YAWN);
            S.sleep_pending = 1;
            return;
        }
    }

    if (S.state != ST_IDLE || S.act) return;

    /* needs he says out loud (the phone speaks them) */
    if (S.alone > 60.0f) {
        if (d[DR_HUNGRY] > 0.75f && S.t - S.last_call_hungry > CALL_HUNGRY_GAP) {
            if (d[DR_HUNGRY] > 0.9f && S.alone > CALL_HUNGRY_GAP) {
                fed();                                    /* nobody came: he finds a snack himself */
                bump(DR_HUNGRY, 0.15f);                   /* (only a small one) */
                S.emo = EMO_HAPPY; S.inten = 0.5f;
                play(ACT_EAT);
            } else {
                play(ACT_BELLY_RUB);
                push_event(EV_HUNGRY);
            }
            S.last_call_hungry = S.t;
            return;
        }
        if (d[DR_BORED] > 0.8f && d[DR_SLEEPY] < 0.8f && S.t - S.last_call_bored > CALL_BORED_GAP) {
            S.last_call_bored = S.t;
            S.dr[DR_BORED] -= 0.3f;
            play(ACT_WAVE);
            push_event(EV_BORED);
            return;
        }
    }

    /* idle life: now and then a little scene */
    if (S.t >= S.next_idle) idle_scene();
}

static void compose(float dt)
{
    ch_pose_t *p = &S.out;
    ch_pose_reset(p);

    /* the default face: 懒羊羊's heavy lids and a small content smile */
    p->v[CH_LID_L] = p->v[CH_LID_R] = 0.3f;
    p->v[CH_SMILE] = 0.15f;

    /* 1. base loop (crossfaded) */
    S.base_t += dt;
    S.base_prev_t += dt;
    if (S.base_fade < 1) {
        S.base_fade += dt / BASE_FADE_S;
        if (S.base_fade >= 1) { S.base_fade = 1; S.base_prev = NULL; }
    }
    if (S.base_prev) ch_clip_eval(S.base_prev, S.base_prev_t, p, 1);
    if (S.base) ch_clip_eval(S.base, S.base_t, p, S.base_fade);

    /* 2. the feeling on top, then the drives: sleepiness, fear, a hungry daydream, good mood */
    float k = S.inten < 0.35f ? (S.inten > 0 ? 0.35f : 0) : S.inten;
    if (S.emo != EMO_CALM) preset(S.emo, k, p);
    float sk = clamp01((S.dr[DR_SLEEPY] - 0.35f) / 0.6f);
    if (S.state == ST_IDLE || S.state == ST_THINK) preset(EMO_SLEEPY, 0.9f * sk, p);
    else if (S.state == ST_LISTEN || S.state == ST_TALK) preset(EMO_SLEEPY, 0.45f * sk, p);
    if (S.emo != EMO_SCARED && S.dr[DR_FEAR] > 0.15f) preset(EMO_SCARED, 0.8f * S.dr[DR_FEAR], p);
    if (S.state == ST_IDLE && S.dr[DR_HUNGRY] > 0.65f) {
        float dream = 0.5f + 0.5f * sinf(S.t * 0.45f);                   /* the drool comes and goes */
        p->v[CH_DROOL] += (S.dr[DR_HUNGRY] - 0.65f) / 0.35f * dream * dream;
    }
    if (S.state == ST_IDLE && S.dr[DR_JOY] > 0.4f) p->v[CH_SMILE] += 0.4f * (S.dr[DR_JOY] - 0.4f);

    /* 3. action clip */
    if (S.act) {
        S.act_t += dt;
        float remain = S.act->dur - S.act_t;
        if (S.act_ending || remain < ACT_FADE_S) S.act_w -= dt / ACT_FADE_S;
        else S.act_w += dt / ACT_FADE_S;
        S.act_w = clamp01(S.act_w);
        ch_clip_eval(S.act, S.act_t, p, S.act_w);
        if (S.act_t >= S.act->dur || (S.act_ending && S.act_w <= 0)) { S.act = NULL; S.act_ending = 0; }
    }
}

static void procedural(float dt)
{
    ch_pose_t *p = &S.out;
    float *v = p->v;
    const float t = S.t;

    /* breathing: period by state and feeling */
    float period = 3.4f;
    if (S.state == ST_SLEEP) period = 5.0f;
    else if (S.emo == EMO_SCARED) period = 1.3f;
    else if (S.emo == EMO_EXCITED || S.emo == EMO_ANGRY) period = 2.0f;
    S.breath += dt / period;
    float br = sinf(S.breath * TWO_PI_F) * (S.state == ST_SLEEP ? 1.8f : 1.0f);
    v[CH_R(J_CHEST, 0)] += 0.015f * br;
    v[CH_R(J_HEAD, 0)] += 0.02f * br;
    v[CH_R(J_UAL, 2)] += 0.03f * br;
    v[CH_R(J_UAR, 2)] -= 0.03f * br;
    v[CH_SY] += 0.012f * br;

    /* blinks: kind and pace by mood */
    if (S.state != ST_SLEEP) {
        if (S.blink_t < 0 && t >= S.next_blink) S.blink_t = t;
        if (S.blink_t >= 0) {
            float k = t - S.blink_t, dur = S.emo == EMO_SLEEPY || S.dr[DR_SLEEPY] > 0.6f ? 0.42f : 0.18f;
            float b = k < dur ? sinf(k / dur * 3.14159f) : 0;
            v[CH_LID_L] = v[CH_LID_L] > b ? v[CH_LID_L] : b;
            v[CH_LID_R] = v[CH_LID_R] > b ? v[CH_LID_R] : b;
            if (k >= dur) {
                S.blink_t = -1;
                float lo = 2.0f, hi = 5.5f;
                if (S.emo == EMO_SCARED) { lo = 0.7f; hi = 2.0f; }
                if (S.emo == EMO_SLEEPY || S.dr[DR_SLEEPY] > 0.6f) { lo = 3.0f; hi = 7.0f; }
                S.next_blink = t + frand(lo, hi);
                if (rnd() < 0.2f) S.next_blink = t + 0.25f;            /* a double blink */
            }
        }
    } else {
        S.blink_t = -1;
    }

    /* gaze: at the child when listening or talking, wandering otherwise; the head follows a little */
    if (t >= S.next_gaze) {
        if (S.state == ST_LISTEN || S.state == ST_TALK) { S.gaze_tx = frand(-0.15f, 0.15f); S.gaze_ty = frand(-0.1f, 0.15f); }
        else if (rnd() < 0.4f) { S.gaze_tx = 0; S.gaze_ty = 0; }
        else { S.gaze_tx = frand(-0.9f, 0.9f); S.gaze_ty = frand(-0.3f, 0.6f); }
        S.next_gaze = t + frand(1.5f, 4.5f);
    }
    float gk = 1 - expf(-5 * dt);
    S.gaze_x += (S.gaze_tx - S.gaze_x) * gk;
    S.gaze_y += (S.gaze_ty - S.gaze_y) * gk;
    float wander = 1 - fabsf(v[CH_GAZE_X]) - fabsf(v[CH_GAZE_Y]);   /* clips that set the gaze win */
    if (wander < 0) wander = 0;
    v[CH_GAZE_X] += S.gaze_x * wander;
    v[CH_GAZE_Y] += S.gaze_y * wander;
    if (S.state == ST_IDLE && !S.act) {
        v[CH_R(J_NECK, 1)] += 0.3f * S.gaze_x;
        v[CH_R(J_HEAD, 1)] += 0.35f * S.gaze_x;
        v[CH_R(J_HEAD, 0)] -= 0.15f * S.gaze_y;
    }

    /* "mm-hmm" while listening */
    float kn = t - S.nod_t;
    if (S.state == ST_LISTEN && kn >= 0 && kn < 0.4f) v[CH_R(J_HEAD, 0)] += 0.12f * sinf(3.14159f * kn / 0.4f);

    /* the mouth follows the voice */
    if (S.state == ST_TALK) {
        if (t - S.last_voice > 0.4f) {                                 /* no timing from the phone: made-up syllables */
            if (t >= S.next_syll) {
                static const uint8_t kinds[] = { VIS_A, VIS_O, VIS_E, VIS_A, VIS_U, VIS_A };
                S.lip = frand(0.45f, 1.0f);
                S.lip_kind = kinds[(int)(rnd() * 6) % 6];
                float hold = frand(0.1f, 0.22f);
                if (rnd() < 0.12f) { S.lip = 0; hold = 0.35f; }
                S.next_syll = t + hold;
            }
        }
        float size = 1.0f;
        switch (S.emo) {
        case EMO_ANGRY: case EMO_EXCITED: size = 1.3f; break;
        case EMO_CALM: size = 0.75f; break;
        case EMO_SLEEPY: case EMO_SHY: case EMO_SAD: size = 0.55f; break;
        default: break;
        }
        if (S.loud > 0) size *= 0.6f + 0.6f * S.loud;
        if (S.dr[DR_SLEEPY] > 0.6f) size *= 1.0f - 0.8f * (S.dr[DR_SLEEPY] - 0.6f);   /* a sleepy mumble */
        float m = clamp01(S.lip * size);
        if (m > v[CH_MOUTH]) v[CH_MOUTH] = m;
        if (m > 0.08f) {
            int kind = (int)S.lip_kind;
            if (S.emo == EMO_ANGRY && S.inten > 0.5f && kind != VIS_LAUGH) kind = VIS_TEETH;
            if (v[CH_MOUTH_KIND] == VIS_REST) v[CH_MOUTH_KIND] = (float)kind;
        }
        v[CH_R(J_HEAD, 0)] += 0.05f * m;                             /* the head opens with the mouth */
        S.lip *= expf(-dt / 0.09f);
    } else {
        S.lip = 0;
    }
    if (S.emph > 0) {
        v[CH_R(J_HEAD, 0)] -= 0.07f * sinf(S.emph * 3.14159f);
        v[CH_SY] += 0.02f * sinf(S.emph * 3.14159f);
        S.emph -= dt / 0.22f;
        if (S.emph < 0) S.emph = 0;
    }

    /* trembling: fast noise on the head, arms and body */
    float tr = clamp01(v[CH_TREMBLE]);
    if (tr > 0.01f) {
        float n1 = sinf(t * 37.0f) + 0.5f * sinf(t * 53.0f), n2 = cosf(t * 41.0f);
        v[CH_R(J_HEAD, 2)] += 0.03f * tr * n1;
        v[CH_R(J_HEAD, 1)] += 0.02f * tr * n2;
        v[CH_R(J_UAL, 2)] += 0.04f * tr * n2;
        v[CH_R(J_UAR, 2)] += 0.04f * tr * n1;
        v[CH_TX] += 0.004f * tr * n1;
    }

    /* ears follow the head with a little bounce (spring) */
    float hz = v[CH_R(J_HEAD, 2)];
    float vel = dt > 0 ? (hz - S.head_z_prev) / dt : 0;
    S.head_z_prev = hz;
    for (int i = 0; i < 2; i++) {
        float target = -0.25f * vel * (i == 0 ? 1 : 1);
        S.ear_v[i] += (target - S.ear_x[i]) * 60.0f * dt - S.ear_v[i] * 8.0f * dt;
        S.ear_x[i] += S.ear_v[i] * dt;
        if (S.ear_x[i] > 0.5f) S.ear_x[i] = 0.5f;
        if (S.ear_x[i] < -0.5f) S.ear_x[i] = -0.5f;
    }
    v[CH_R(J_EAR_L, 2)] += S.ear_x[0];
    v[CH_R(J_EAR_R, 2)] += S.ear_x[1];
    v[CH_R(J_CURL, 2)] += 0.6f * S.ear_x[0];
    v[CH_R(J_TAIL, 2)] += 0.03f * br;

    /* keep things in range */
    v[CH_LID_L] = clamp01(v[CH_LID_L]); v[CH_LID_R] = clamp01(v[CH_LID_R]);
    v[CH_WIDE] = clamp01(v[CH_WIDE]); v[CH_MOUTH] = clamp01(v[CH_MOUTH]);
    v[CH_BLUSH] = clamp01(v[CH_BLUSH]); v[CH_TEAR] = clamp01(v[CH_TEAR]);
    v[CH_SWEAT] = clamp01(v[CH_SWEAT]); v[CH_BUBBLE] = clamp01(v[CH_BUBBLE]);
    v[CH_DROOL] = clamp01(v[CH_DROOL]); v[CH_BROW_UP] = clamp01(v[CH_BROW_UP]);
    if (v[CH_SMILE] > 1) v[CH_SMILE] = 1;
    if (v[CH_SMILE] < -1) v[CH_SMILE] = -1;
}

void ch_tick(float dt)
{
    if (dt < 0) dt = 0;
    if (dt > 0.1f) dt = 0.1f;
    S.t += dt;
    director(dt);
    compose(dt);
    procedural(dt);
}

const ch_pose_t *ch_pose(void) { return &S.out; }

/* ------------------------------------------------------------------ names */

const char *ch_state_name(ch_state_t s)
{
    static const char *n[ST_COUNT] = { "idle", "listen", "think", "talk", "sleep", "happy" };
    return (s >= 0 && s < ST_COUNT) ? n[s] : "?";
}

const char *ch_emotion_name(ch_emotion_t e)
{
    static const char *n[EMO_COUNT] = { "calm", "happy", "excited", "angry", "scared", "sad", "shy", "smug", "sleepy" };
    return (e >= 0 && e < EMO_COUNT) ? n[e] : "?";
}

const char *ch_action_name(ch_action_t a)
{
    const ch_clip_t *c = ch_clip_action(a);
    return c ? c->name : (a == ACT_NONE ? "none" : "?");
}

void ch_describe(char *buf, int n)
{
    if (S.act) snprintf(buf, n, "%s/%s %s", ch_state_name(S.state), ch_emotion_name(S.emo), S.act->name);
    else snprintf(buf, n, "%s/%s", ch_state_name(S.state), ch_emotion_name(S.emo));
}

/* ------------------------------------------------------------------ drives API */

float ch_drive(ch_drive_t d) { return (d >= 0 && d < DR_COUNT) ? S.dr[d] : 0; }

void ch_set_drive(ch_drive_t d, float v)
{
    if (d >= 0 && d < DR_COUNT) S.dr[d] = clamp01(v);
}

const char *ch_drive_name(ch_drive_t d)
{
    static const char *n[DR_COUNT] = { "sleepy", "hungry", "bored", "fear", "joy" };
    return (d >= 0 && d < DR_COUNT) ? n[d] : "?";
}

void ch_set_clock(float hour)
{
    if (hour < 0 || hour >= 24) { S.hour = -1; return; }
    S.hour = hour;
    S.hour_t = S.t;
}

ch_event_t ch_poll_event(void)
{
    if (S.ev_n == 0) return EV_NONE;
    ch_event_t e = (ch_event_t)S.ev[S.ev_head];
    S.ev_head = (S.ev_head + 1) % (int)sizeof(S.ev);
    S.ev_n--;
    return e;
}

const char *ch_event_name(ch_event_t e)
{
    static const char *n[EV_COUNT] = { "none", "asleep", "woke", "woke_grumpy", "woke_hungry", "bored", "hungry", "hello", "food" };
    return (e >= 0 && e < EV_COUNT) ? n[e] : "?";
}

void ch_describe_drives(char *buf, int n)
{
    snprintf(buf, n, "Z%d H%d B%d F%d J%d", (int)(S.dr[DR_SLEEPY] * 99), (int)(S.dr[DR_HUNGRY] * 99),
             (int)(S.dr[DR_BORED] * 99), (int)(S.dr[DR_FEAR] * 99), (int)(S.dr[DR_JOY] * 99));
}
