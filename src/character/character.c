#include "character.h"
#include "clips.h"
#include "expr.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define TWO_PI_F 6.28318530718f

/* ------------------------------------------------------------------ pose ops */

void ch_pose_reset(ch_pose_t *p)
{
    memset(p, 0, sizeof(*p));
    p->v[CH_SX] = p->v[CH_SY] = p->v[CH_SZ] = 1;
    p->v[CH_EYE_PIC] = p->v[CH_BROW_PIC] = p->v[CH_MOUTH_PIC] = -1;
}

void ch_pose_blend(ch_pose_t *dst, const ch_pose_t *src, const uint8_t *mask, float w)
{
    for (int i = 0; i < CH_COUNT; i++) {
        if (mask && !mask[i]) continue;
        if (CH_HELD(i)) { if (w >= 0.5f) dst->v[i] = src->v[i]; continue; }
        dst->v[i] = dst->v[i] * (1 - w) + src->v[i] * w;
    }
}

/* ------------------------------------------------------------------ state */

#define BASE_FADE_S     0.45f       /* crossfade between base loops */
#define ACT_FADE_S      0.25f       /* action clips fade in / out (eased) */
#define XFADE_S         0.45f       /* a move replaced by another fades out this long (eased) */
#define EMO_BLEND_S     0.5f        /* one feeling melts into the next this long */
#define STATE_MIN_S     1.5f        /* a state shows at least this long before the next one comes in */
#define FACE_SWAP_MAX_S 0.3f        /* a new face waits for a blink at most this long */
#define STATE_WAIT_S    2.5f        /* a state's move waits at most this long for the one playing to finish */
#define DIARY_S         180.0f      /* what he did alone in the last 3 min is told to the agent */
#define FEEL_MIN_S      4.0f        /* a feeling fades back to calm in 4-6 s, whatever its strength */
#define FEEL_MAX_S      6.0f

/* drives (see character.h); rates are per second. He never sleeps (2026-12-13): very sleepy, he just yawns a lot */
#define SLEEPY_AWAKE_S  1200.0f     /* awake and busy: empty -> full this long */
#define SLEEPY_ALONE_X  4.0f        /* ...this much faster when idle and alone */
#define ALONE_DROWSY_S  45.0f       /* alone this long counts as "alone" */
#define HUNGRY_S        1800.0f     /* empty -> starving */
#define BORED_S         240.0f      /* alone and awake: not bored -> very bored */
#define FEAR_CALM_S     25.0f
#define JOY_FADE_S      600.0f
#define CALL_BORED_GAP  480.0f      /* at most one "come play with me" every 8 min */
#define CALL_HUNGRY_GAP 600.0f
#define HELLO_AFTER_S   300.0f      /* the child back after this long: a happy hello */
#define CAKE_FULL_AT    3.0f        /* this many cakes lately: full */
#define CAKE_FORGET_S   90.0f       /* one cake "digested" every this long */

static struct {
    float t;
    ch_state_t   state;
    ch_emotion_t emo;
    float        inten;
    float        inten_seen, fade_rate;   /* a new strength (from anywhere): it fades to 0 in 4-6 s */
    /* one living soul: feelings melt into each other, the body has weight, faces change in a blink */
    ch_emotion_t emo_cur, emo_old;          /* the feeling shown and the one melting away */
    float        k_cur, k_old, emo_mix;     /* their strengths; emo_mix 0 -> 1 over EMO_BLEND_S */
    float        feel_t;                    /* when the last state came in */
    int          feel_wait;                 /* a state waiting for STATE_MIN_S (index in FEELS), -1 none */
    float        antic_t;                   /* a small breath in before a new state */
    int          ex_shown;                  /* the face on screen; a new one waits for a blink */
    float        ex_wait_t;                 /* since when a new face waits */
    int          body_init;
    /* the mouth always talks: while his voice is on, the speech owns the mouth (moves keep the body) */
    float        voice_t, speak_w;
    float        look_w;                    /* alone, how much the head follows the eyes (eased) */          /* last time his voice was loud; how much speech owns the mouth */
    /* feelings linger: after a strong feeling, a softer echo of it for a few seconds (aftermath) */
    ch_emotion_t res_emo;                   /* EMO_SAD after crying, SCARED, ANGRY, HAPPY (glow); CALM none */
    float        res_k, res_left, res_dur;
    int          res_sniff;                 /* the sniff / sigh of the aftermath was played */
    /* moves are never cut: a state's move waits for the one playing to finish (max STATE_WAIT_S) */
    ch_action_t  pend_act;
    float        pend_until;
    float        body_x[CH_SZ + 1], body_v[CH_SZ + 1];   /* the body's own position and speed (weight) */
    float        alone;             /* seconds since the last event */
    float        dr[DR_COUNT];      /* drives 0..1 */
    float        hour;              /* local time when set (-1 = unknown), advanced with t */
    float        hour_t;            /* S.t when the hour was set */
    float        last_call_bored, last_call_hungry;
    ch_action_t  queue[2];          /* scenes to play after the current one */
    int          nq;
    uint8_t      ev[8];             /* events for the phone (ring) */
    int          ev_head, ev_n;

    const ch_clip_t *base, *base_prev;
    float base_t, base_prev_t, base_fade;

    const ch_clip_t *act;
    ch_action_t act_id;
    float act_t, act_w;
    int   act_ending;
    int   act_prio;                 /* PRIO_*: what may cut it short */
    const ch_clip_t *act_prev;      /* the move it replaced, fading out (no jump) */
    float act_prev_t, act_prev_w;

    struct { const char *deed; float t; } diary[6];   /* what he did by himself lately (newest last) */
    int   in_state;                 /* the agent's state (not calm) still shows: no moves of his own alone */

    /* listening to the child */
    float hear, hear_t, hear_s;     /* the child's voice: last level, when it came, smoothed */
    float listen_t;                 /* when listening started */
    int   voice_on;                 /* the child is speaking now */
    float voice_start, voice_last;  /* this stretch of speech: start, last time heard */
    float soft;                     /* how long the voice has been soft */
    int   cup_done;                 /* hand to the ear: once per turn */
    float ack_t;                    /* "got it": when */
    int   held_cue;                 /* the held face comes from a cue (a state's held face wins over it) */
    int   n_diary;

    /* procedural */
    float breath;                   /* phase 0..1 */
    float blink_t, next_blink;
    float gaze_x, gaze_y, gaze_tx, gaze_ty, next_gaze;
    float lip, lip_kind;            /* mouth from the voice: 0..1 and a ch_viseme_t */
    float last_voice, next_syll, loud, loud_t;   /* last_voice: real syllable marks; loud_t: loudness from the speaker */
    float emph;                     /* head pop on a stressed word */
    float nod_t;
    float next_idle, idle_min, idle_max;
    float head_z_prev, ear_x[2], ear_v[2];
    uint32_t rng;

    /* the face (expr.h): the expression held now, until when, and a strong moment that overrides it */
    int   ex;
    float ex_next;
    int   peak;
    float peak_until;
    int   held_ex;                  /* a feeling's own face (ch_feel: curious, confused), until held_until */
    float held_until;
    float next_gesture;             /* talking / listening: the next hand gesture may come then */
    float talk_m;                   /* how open the speaking mouth is this frame (0 = between syllables) */
    float cakes;                    /* cakes eaten lately (one fades every CAKE_FORGET_S) */

    ch_pose_t out;
} S;

static float rnd(void)
{
    S.rng = S.rng * 1664525u + 1013904223u;
    return (S.rng >> 8) / 16777216.0f;
}

static float frand(float a, float b) { return a + (b - a) * rnd(); }
static float clamp01(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }
static float ease01(float x) { x = clamp01(x); return x * x * (3 - 2 * x); }

static void set_base(const ch_clip_t *c)
{
    if (c == S.base) return;
    S.base_prev = S.base;
    S.base_prev_t = S.base_t;
    S.base = c;
    S.base_t = 0;
    S.base_fade = S.base_prev ? 0 : 1;
}

/* Who may cut a move short. A higher or equal priority replaces the move playing; a lower one waits
 * (a scene in the queue) or is dropped. PRIO_OWN: what he does by himself (idle moves, gestures while
 * talking, scratching his head while thinking). PRIO_FEEL: the agent's state and everything asked for.
 * PRIO_KEEP: the cake scene, nothing cuts it. */
enum { PRIO_OWN, PRIO_FEEL, PRIO_KEEP };

/** Start a move; the one it replaces fades out while this one fades in. false: not started. */
static bool play_now(ch_action_t a, int prio);

static bool play_p(ch_action_t a, int prio)
{
    const ch_clip_t *c = ch_clip_action(a);
    if (!c) return false;
    if (S.act && prio < S.act_prio) {
        if (prio == PRIO_FEEL && S.nq < 2) S.queue[S.nq++] = a;   /* after the cake */
        return false;
    }
    if (S.act && prio == PRIO_FEEL && S.act_prio == PRIO_FEEL && !S.act_ending && a != S.pend_act) {
        /* a state's move playing (a cheer, a hop): it finishes, the new one comes after (never cut in the air) */
        S.pend_act = a;
        S.pend_until = S.t + STATE_WAIT_S;
        return false;
    }
    return play_now(a, prio);
}

static bool play_now(ch_action_t a, int prio)
{
    const ch_clip_t *c = ch_clip_action(a);
    if (!c) return false;
    if (S.pend_act == a) S.pend_act = ACT_NONE;
    if (S.act) {                                         /* crossfade from the old move */
        S.act_prev = S.act;
        S.act_prev_t = S.act_t;
        S.act_prev_w = S.act_w;
    }
    S.act = c;
    S.act_id = a;
    S.act_t = 0;
    S.act_w = 0;
    S.act_ending = 0;
    S.act_prio = prio;
    return true;
}

static void play(ch_action_t a) { play_p(a, a == ACT_CAKE || a == ACT_CAKE_STORY || a == ACT_WAKE ? PRIO_KEEP : PRIO_FEEL); }

/** He did this by himself: kept so the agent can know (a child asks "why did you rub your belly?"). */
static void diary(const char *deed)
{
    if (S.n_diary == (int)(sizeof(S.diary) / sizeof(S.diary[0]))) {
        memmove(&S.diary[0], &S.diary[1], sizeof(S.diary[0]) * (S.n_diary - 1));
        S.n_diary--;
    }
    S.diary[S.n_diary].deed = deed;
    S.diary[S.n_diary].t = S.t;
    S.n_diary++;
}

/** A move of his own while alone, written in the diary. */
static void own(ch_action_t a, const char *deed)
{
    if (play_p(a, PRIO_OWN)) diary(deed ? deed : ch_action_name(a));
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
    S.voice_last = S.ack_t = -100;
    S.feel_wait = -1; S.antic_t = S.feel_t = -100; S.ex_shown = -1;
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

/** His own moves end softly when the conversation needs him (listen, talk); a state's move or the cake
 *  plays to its end. */
static void end_own_move(void) { if (S.act && S.act_prio == PRIO_OWN) S.act_ending = 1; }

void ch_set_state(ch_state_t s)
{
    if (s < 0 || s >= ST_COUNT) return;
    float was_alone = S.alone;
    touch();
    S.nq = 0;
    ch_state_t was = S.state;
    if (s == ST_LISTEN && was == ST_IDLE && was_alone > HELLO_AFTER_S) {
        S.emo = EMO_EXCITED;                             /* you're back! */
        S.inten = 0.6f;
        bump(DR_JOY, 0.3f);
        push_event(EV_HELLO);
    }
    if (s == ST_LISTEN) {
        if (was != ST_LISTEN) { S.listen_t = S.t; S.voice_on = 0; S.voice_last = -100; S.soft = 0; S.cup_done = 0; }
        end_own_move();
        S.n_diary = 0;                                   /* the agent was told (when the chat started) */
    }
    if (s == ST_THINK && rnd() < 0.4f) play_p(ACT_SCRATCH_HEAD, PRIO_OWN);   /* else just the think loop */
    if (s == ST_TALK) end_own_move();
    S.state = s;
    set_base(ch_clip_base(s, S.emo));
    S.ex_next = 0;                                       /* a new state: pick the face again */
    if (s == ST_TALK || s == ST_LISTEN) S.next_gesture = S.t + frand(1.2f, 3.0f);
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
    if (body != ACT_NONE) play_p(body, PRIO_FEEL);      /* the state's own move (waits for one playing) */
    /* the first second of a very strong feeling: a scream / a shout, then the feeling's usual faces */
    if (i >= 0.6f && e == EMO_EXCITED) { S.peak = EX_SPARKLE; S.peak_until = S.t + 0.8f; }   /* big eyes: a moment */
    else if (i >= 0.8f && e == EMO_SCARED) { S.peak = EX_TERROR; S.peak_until = S.t + 1.4f; }
    else if (i >= 0.8f && e == EMO_ANGRY) { S.peak = EX_SHOUT; S.peak_until = S.t + 1.1f; }
    else S.peak_until = 0;
    S.held_until = 0;
    S.ex_next = 0;
    if (S.state == ST_TALK) set_base(ch_clip_base(ST_TALK, e));
}

/* The agent's one list. Each name is an emotion at a fixed level (ch_set_emotion plays the body that
 * goes with it: laugh, cry, shiver, stomp, yawn, blush, and the terror / shout peaks from 0.8), plus a
 * moment of its own for a few: played first, so it takes the place of the level's body. */
typedef struct { const char *name; ch_emotion_t emo; float level; ch_action_t act; int react; int ex; } feel_t;
static const feel_t FEELS[] = {
    { "calm",      EMO_CALM,    0.3f,  ACT_NONE,     -1, -1 },
    { "happy",     EMO_HAPPY,   0.65f, ACT_NONE,     -1, -1 },
    { "laughing",  EMO_HAPPY,   0.95f, ACT_NONE,     -1, -1 },          /* laughs */
    { "excited",   EMO_EXCITED, 0.9f,  ACT_CHEER,    -1, -1 },          /* arms up, hop */
    { "curious",   EMO_CALM,    0.5f,  ACT_CHIN,     -1, EX_CURIOUS },          /* hand to the chin */
    { "confused",  EMO_CALM,    0.4f,  ACT_NONE,     RE_QUESTION, EX_CONFUSED }, /* scratches his head */
    { "surprised", EMO_EXCITED, 0.5f,  ACT_NONE,     RE_SURPRISE, -1 }, /* jumps, shocked face */
    { "crying",    EMO_SAD,     0.95f, ACT_NONE,     -1, -1 },          /* cries */
    { "scared",    EMO_SCARED,  0.6f,  ACT_NONE,     -1, -1 },          /* shivers */
    { "furious",   EMO_ANGRY,   0.95f, ACT_NONE,     -1, -1 },          /* shouts, stomps */
    { "sleepy",    EMO_SLEEPY,  0.7f,  ACT_NONE,     -1, -1 },          /* yawns */
    { "hungry",    EMO_EXCITED, 0.7f,  ACT_NONE,     RE_DROOL, -1 },    /* licks his lips, drools */
    /* old emotion names (an agent set up before the one list) */
    { "smug",      EMO_SMUG,    0.7f,  ACT_NONE,     -1, -1 },
    { "angry",     EMO_ANGRY,   0.65f, ACT_NONE,     -1, -1 },
    { "neutral",   EMO_CALM,    0.3f,  ACT_NONE,     -1, -1 },
};
#define N_FEELS 12                                       /* the list; the rest are old names */

static void feel_now(int i);

bool ch_feel(const char *name)
{
    for (unsigned i = 0; name && i < sizeof(FEELS) / sizeof(FEELS[0]); i++) {
        if (strcmp(name, FEELS[i].name)) continue;
        if (S.t - S.feel_t < STATE_MIN_S) { S.feel_wait = (int)i; return true; }   /* the last one shows a bit more */
        feel_now((int)i);
        return true;
    }
    return false;
}

static void feel_now(int i)
{
    {
        const feel_t *f = &FEELS[i];
        S.feel_wait = -1;
        S.feel_t = S.t;
        const int calm = !strcmp(f->name, "calm") || !strcmp(f->name, "neutral");
        if (!calm) S.antic_t = S.t;                      /* a small breath in: the change has a beginning */
        /* comfort lifts a sad / scared aftermath in steps, never at once: "a smile through tears" */
        if ((f->emo == EMO_HAPPY || f->emo == EMO_EXCITED) && (S.res_emo == EMO_SAD || S.res_emo == EMO_SCARED))
            S.res_k *= 0.5f;
        if (!calm) end_own_move();                       /* a state always wins: his alone move fades out */
        if (f->react >= 0) {                             /* a reaction brings its own moment (after: it */
            if (f->react != RE_DROOL) ch_set_emotion(f->emo, f->level);   /* keeps its shocked face) */
            ch_react((ch_react_t)f->react);
        } else {
            if (f->act != ACT_NONE) play(f->act);
            ch_set_emotion(f->emo, f->level);
        }
        if (f->ex >= 0) { S.held_ex = f->ex; S.held_until = S.t + 5.0f; S.held_cue = 0; }
        S.in_state = !calm;                              /* calm: his resting self */
    }
}

const char *ch_feel_name(int i) { return i >= 0 && i < N_FEELS ? FEELS[i].name : NULL; }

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
    if (a == ACT_EAT) fed();                             /* food: never too lazy for that */
    int effort = a == ACT_JUMP || a == ACT_CHEER || a == ACT_STOMP || a == ACT_WAVE || a == ACT_STRETCH;
    float lazy = (S.dr[DR_SLEEPY] - 0.45f) * 1.6f - 0.4f * S.dr[DR_JOY];
    if (effort && S.dr[DR_FEAR] < 0.3f && !(S.act && S.act_prio == PRIO_KEEP) && rnd() < lazy) {
        play(ACT_SIGH);                                  /* "哎呀…好累呀" first */
        S.queue[0] = a;
        S.nq = 1;
    } else {
        S.nq = 0;
        play(a);
    }
}

bool ch_action_playing(void) { return S.act != NULL; }

int ch_alone_deeds(const char **out, int max)
{
    int n = 0;
    for (int i = S.n_diary - 1; i >= 0 && n < max; i--) {
        if (S.t - S.diary[i].t > DIARY_S) break;
        int seen = 0;
        for (int k = 0; k < n; k++) seen |= !strcmp(out[k], S.diary[i].deed);
        if (!seen) out[n++] = S.diary[i].deed;
    }
    return n;
}

void ch_cake(void)
{
    touch();
    const int full = S.cakes + 1 >= CAKE_FULL_AT;
    S.cakes += 1;
    fed();
    bump(DR_SLEEPY, -0.15f);                             /* cake! wide awake */
    S.emo = EMO_EXCITED;
    S.inten = full ? 0.55f : 0.9f;
    S.peak_until = 0;
    S.ex_next = 0;
    S.nq = 0;
    play(ACT_CAKE);
    if (full) {                                          /* the belly is full: rubs it, gets drowsy */
        bump(DR_SLEEPY, 0.35f);
        S.queue[0] = ACT_BELLY_RUB;
        S.queue[1] = ACT_YAWN;
        S.nq = 2;
    }
    push_event(full ? EV_CAKE_FULL : EV_CAKE);
}

void ch_cake_story(void)
{
    touch();
    S.cakes += 1;
    fed();
    bump(DR_SLEEPY, -0.15f);
    S.emo = EMO_EXCITED;
    S.inten = 0.9f;
    S.peak_until = 0;
    S.ex_next = 0;
    S.nq = 0;
    play(ACT_CAKE_STORY);
    push_event(EV_CAKE);
}

void ch_react(ch_react_t r)
{
    touch();
    switch (r) {
    case RE_DROOL:                                       /* food words: wide awake at once, drooling */
        if (S.dr[DR_SLEEPY] > 0.6f) push_event(EV_FOOD);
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
    case RE_SURPRISE:                                    /* in a conversation a small start, the big jump alone */
        bump(DR_SLEEPY, -0.2f);
        play(S.state == ST_IDLE ? ACT_STARTLE : ACT_SURPRISE_SMALL);
        S.peak = EX_SHOCKED; S.peak_until = S.t + (S.state == ST_IDLE ? 1.3f : 0.8f);
        break;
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
    if (S.loud > 0.05f) S.voice_t = S.t;
    S.loud_t = S.t;                 /* fresh loudness drives the mouth (see "the mouth follows the voice") */
}

void ch_nod(void)
{
    S.nod_t = S.t;
    touch();
}

void ch_hear(float level)
{
    S.hear = clamp01(level);
    S.hear_t = S.t;
}

void ch_heard(void)
{
    touch();
    S.ack_t = S.t;
    S.voice_on = 0;
}

const char *ch_cue_name(ch_cue_t c)
{
    static const char *n[CUE_COUNT] = { "happy", "funny", "sad", "scary", "food", "wow", "question" };
    return (c >= 0 && c < CUE_COUNT) ? n[c] : "?";
}

void ch_cue(ch_cue_t c)
{
    if (c < 0 || c >= CUE_COUNT || S.state != ST_LISTEN) return;
    touch();
    static const uint8_t face_of[CUE_COUNT] = { EX_CONTENT, EX_HAPPY, EX_WORRIED, EX_WORRIED, EX_HAPPY, EX_CURIOUS, EX_CURIOUS };
    play_p((ch_action_t)(ACT_CUE_HAPPY + c), PRIO_OWN);    /* a state's move playing: it wins */
    if (!(S.held_until > S.t && !S.held_cue)) {           /* a state's held face wins too */
        S.held_ex = face_of[c];
        S.held_until = S.t + 3.0f;
        S.held_cue = 1;
    }
}

void ch_tap(void)
{
    touch();
    bump(DR_JOY, 0.03f);
    if (!S.act) {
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
    const int alone = S.state == ST_IDLE && S.alone > ALONE_DROWSY_S;
    const float night = sleep_rhythm();

    float rate = (1.0f + 2.0f * night) / SLEEPY_AWAKE_S;
    if (alone) rate *= SLEEPY_ALONE_X * (0.6f + 0.6f * d[DR_BORED]);   /* bored and alone: drowsy fast */
    if (S.state == ST_LISTEN || S.state == ST_TALK) rate = -0.5f / SLEEPY_AWAKE_S;  /* talking keeps him up */
    d[DR_SLEEPY] += rate * dt;
    d[DR_HUNGRY] += dt / HUNGRY_S * (meal_time() ? 2.0f : 1.0f);
    if (S.state == ST_IDLE && S.alone > 20.0f) d[DR_BORED] += dt / BORED_S;
    else if (S.state != ST_IDLE) d[DR_BORED] -= dt / 30.0f;
    d[DR_FEAR] -= dt / FEAR_CALM_S;
    d[DR_JOY] -= dt / JOY_FADE_S;
    for (int i = 0; i < DR_COUNT; i++) d[i] = clamp01(d[i]);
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
        if (r <= 0 || i == n - 1) { own(pick[i].a, NULL); break; }
    }
    /* bored: scenes come more often; sleepy: less */
    float k = 1.0f - 0.4f * bo + 0.3f * sl;
    S.next_idle = S.t + k * frand(S.idle_min, S.idle_max);
}

static void director(float dt)
{
    S.alone += dt;
    drives_tick(dt);
    if (S.cakes > 0) { S.cakes -= dt / CAKE_FORGET_S; if (S.cakes < 0) S.cakes = 0; }
    const float *d = S.dr;

    /* feelings linger: while a strong feeling shows, its echo is full; when it has gone, the echo fades over
     * a few seconds (after crying 10 s, scared / furious / laughing 7 s) */
    {
        ch_emotion_t r = EMO_CALM; float dur = 0;
        if (S.inten > 0.3f) switch (S.emo) {
            case EMO_SAD:     if (S.inten >= 0.8f) { r = EMO_SAD; dur = 10; } break;
            case EMO_SCARED:  r = EMO_SCARED; dur = 7; break;
            case EMO_ANGRY:   if (S.inten >= 0.8f) { r = EMO_ANGRY; dur = 7; } break;
            case EMO_HAPPY:   if (S.inten >= 0.8f) { r = EMO_HAPPY; dur = 7; } break;
            default: break;
        }
        if (r != EMO_CALM) {                             /* the feeling still shows: its echo stays full */
            if (r != S.res_emo) { S.res_k = 0.55f; S.res_sniff = 0; }   /* (comfort's halving is kept) */
            S.res_emo = r; S.res_dur = dur; S.res_left = dur;
        } else if (S.res_emo != EMO_CALM) {              /* it has gone: the echo fades */
            S.res_left -= dt;
            if (S.res_left <= 0) { S.res_emo = EMO_CALM; S.res_k = 0; }
            else if (!S.res_sniff && S.state != ST_TALK && S.res_emo == EMO_SAD && S.res_left < S.res_dur - 1) {
                S.res_sniff = 1;                         /* a sniff / sigh after crying */
                play_p(ACT_SIGH, PRIO_OWN);
            }
        }
    }

    /* feelings fade: every new strength goes back to calm in 4-6 s */
    if (S.inten != S.inten_seen) S.fade_rate = S.inten / frand(FEEL_MIN_S, FEEL_MAX_S);
    if (S.inten > 0 && S.state != ST_TALK) {           /* while he talks, his state holds (to his last word) */
        S.inten -= dt * S.fade_rate;
        if (S.inten <= 0.05f) { S.inten = 0; S.in_state = 0; if (S.emo != EMO_SLEEPY) S.emo = EMO_CALM; }
    }
    S.inten_seen = S.inten;

    /* the next queued scene (after a lazy sigh, after waking up) */
    if (!S.act && S.nq > 0) {
        ch_action_t a = S.queue[0];
        S.queue[0] = S.queue[1];
        S.nq--;
        play(a);
    }

    /* talking and listening: now and then a hand gesture that goes with the face */
    if ((S.state == ST_TALK || S.state == ST_LISTEN) && !S.act && S.nq == 0 && S.t >= S.next_gesture) {
        ch_action_t g = (ch_action_t)ch_expr(S.ex)->gesture;
        if (S.state == ST_LISTEN && g != ACT_CHIN) g = ACT_NONE;     /* listening: only the hand to the chin */
        if (g != ACT_NONE && rnd() < (S.state == ST_TALK ? 0.6f : 0.35f)) play_p(g, PRIO_OWN);
        S.next_gesture = S.t + (S.state == ST_TALK ? frand(3.5f, 7.0f) : frand(5.0f, 10.0f));
    }

    if (S.state != ST_IDLE || S.act) return;

    /* In a state (the agent's feeling still shows): none of his own alone moves, no calls. They come back
     * when it has faded (about 20-45 s), and not before idle_min after that. */
    if (S.in_state || S.res_emo != EMO_CALM) {
        if (S.next_idle < S.t + S.idle_min) S.next_idle = S.t + S.idle_min;
        return;
    }

    /* needs he says out loud (the phone speaks them) */
    if (S.alone > 60.0f) {
        if (d[DR_HUNGRY] > 0.75f && S.t - S.last_call_hungry > CALL_HUNGRY_GAP) {
            if (d[DR_HUNGRY] > 0.9f && S.alone > CALL_HUNGRY_GAP) {
                fed();                                    /* nobody came: he finds a snack himself */
                bump(DR_HUNGRY, 0.15f);                   /* (only a small one) */
                S.emo = EMO_HAPPY; S.inten = 0.5f;
                own(ACT_EAT, "snack");
            } else {
                own(ACT_BELLY_RUB, "call-hungry");
                push_event(EV_HUNGRY);
            }
            S.last_call_hungry = S.t;
            return;
        }
        if (d[DR_BORED] > 0.8f && d[DR_SLEEPY] < 0.8f && S.t - S.last_call_bored > CALL_BORED_GAP) {
            S.last_call_bored = S.t;
            S.dr[DR_BORED] -= 0.3f;
            own(ACT_WAVE, "call-bored");
            push_event(EV_BORED);
            return;
        }
    }

    /* idle life: now and then a little scene */
    if (S.t >= S.next_idle) idle_scene();
}

/** The body has weight: every joint follows where the layers want it like a spring with a damper, so
 *  a new state, a cut move or a phase change flows instead of jumping. Ears and tail are looser and swing
 *  a little past. Breathing, blinks, the mouth, nods and gaze come after (procedural) and stay quick. */
static void body_weight(float dt)
{
    float *v = S.out.v;
    if (!S.body_init) {
        for (int c = 0; c <= CH_SZ; c++) { S.body_x[c] = v[c]; S.body_v[c] = 0; }
        S.body_init = 1;
        return;
    }
    const int steps = dt > 1.0f / 60 ? (int)(dt * 60) + 1 : 1;
    const float h = dt / steps;
    for (int c = 0; c <= CH_SZ; c++) {
        const int j = c < CH_ROT_END ? c / 3 : -1;
        if (j == J_JAW || j == J_ROOT) continue;               /* the jaw follows the voice; root is the view */
        float w = 15, z = 0.9f;                                /* stiffness (rad/s) and damping */
        if (j == J_EAR_L || j == J_EAR_R || j == J_TAIL || j == J_CURL) { w = 10; z = 0.45f; }
        else if (j == J_HEAD || j == J_NECK) { w = 17; z = 0.85f; }
        else if (j >= J_UAL && j <= J_HAND_R) { w = 19; z = 0.9f; }
        for (int k = 0; k < steps; k++) {
            S.body_v[c] += (w * w * (v[c] - S.body_x[c]) - 2 * z * w * S.body_v[c]) * h;
            S.body_x[c] += S.body_v[c] * h;
        }
        v[c] = S.body_x[c];
    }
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
    /* one feeling melts into the next (no jump): the old one fades out while the new one comes in */
    const float k_to = S.inten < 0.35f ? (S.inten > 0 ? 0.35f : 0) : S.inten;
    if (S.emo != S.emo_cur) {
        S.emo_old = S.emo_cur; S.k_old = S.k_cur * ease01(S.emo_mix);
        S.emo_cur = S.emo; S.k_cur = 0; S.emo_mix = 0;
    }
    S.emo_mix = clamp01(S.emo_mix + dt / EMO_BLEND_S);
    S.k_cur += (k_to - S.k_cur) * (1 - expf(-dt / 0.15f));       /* the strength glides too */
    {
        const float m = ease01(S.emo_mix);
        if (S.emo_cur != EMO_CALM) preset(S.emo_cur, S.k_cur * m, p);
        if (S.emo_old != EMO_CALM && m < 1) preset(S.emo_old, S.k_old * (1 - m), p);
    }
    if (S.res_emo != EMO_CALM && S.res_emo != S.emo_cur)    /* the echo of a strong feeling, fading */
        preset(S.res_emo, S.res_k * ease01(S.res_left / S.res_dur), p);
    /* the drives show only when no state does: a state always wins (no hunger drool on a happy face) */
    const float sk = S.in_state ? 0 : clamp01((S.dr[DR_SLEEPY] - 0.35f) / 0.6f);
    if (S.state == ST_IDLE || S.state == ST_THINK) preset(EMO_SLEEPY, 0.9f * sk, p);
    else if (S.state == ST_LISTEN || S.state == ST_TALK) preset(EMO_SLEEPY, 0.45f * sk, p);
    if (!S.in_state && S.emo != EMO_SCARED && S.dr[DR_FEAR] > 0.15f) preset(EMO_SCARED, 0.8f * S.dr[DR_FEAR], p);
    if (!S.in_state && S.state == ST_IDLE && S.dr[DR_HUNGRY] > 0.65f) {
        float dream = 0.5f + 0.5f * sinf(S.t * 0.45f);                   /* the drool comes and goes */
        p->v[CH_DROOL] += (S.dr[DR_HUNGRY] - 0.65f) / 0.35f * dream * dream;
    }
    if (!S.in_state && S.state == ST_IDLE && S.dr[DR_JOY] > 0.4f) p->v[CH_SMILE] += 0.4f * (S.dr[DR_JOY] - 0.4f);

    /* 3. action clip (and the one it replaced, fading out) */
    if (S.act_prev) {
        S.act_prev_t += dt;
        S.act_prev_w -= dt / XFADE_S;
        if (S.act_prev_w <= 0 || S.act_prev_t >= S.act_prev->dur) S.act_prev = NULL;
        else ch_clip_eval(S.act_prev, S.act_prev_t, p, ease01(S.act_prev_w));
    }
    if (S.act) {
        S.act_t += dt;
        float remain = S.act->dur - S.act_t;
        if (S.act_ending || remain < ACT_FADE_S) S.act_w -= dt / ACT_FADE_S;
        else S.act_w += dt / ACT_FADE_S;
        S.act_w = clamp01(S.act_w);
        ch_clip_eval(S.act, S.act_t, p, ease01(S.act_w));
        if (S.act_t >= S.act->dur || (S.act_ending && S.act_w <= 0)) { S.act = NULL; S.act_ending = 0; }
    }

    body_weight(dt);
}

/* ------------------------------------------------------------------ face pictures */

/** Which expression: one of the mood's candidates, held a few seconds, then another (so he stays alive).
 *  A mood change that the held face does not fit switches at once. A strong moment (peak) wins. */
static void pick_expression(void)
{
    uint8_t ids[6];
    float w[6];
    if (S.held_until > S.t) { S.ex = S.held_ex; return; }
    ch_emotion_t e = S.emo; float in = S.inten;
    if (S.res_emo != EMO_CALM && (in < 0.3f || e == EMO_CALM))   /* the aftermath: its softer faces */
        { e = S.res_emo; in = 0.4f * ease01(S.res_left / S.res_dur) + 0.1f; }
    int n = ch_expr_candidates(S.state, e, in, S.dr, ids, w, 6);
    if (n <= 0) { S.ex = EX_CALM; return; }
    int fits = 0;
    for (int i = 0; i < n; i++) if (ids[i] == S.ex) fits = 1;
    if (fits && S.t < S.ex_next) return;

    float sum = 0;
    for (int i = 0; i < n; i++) sum += (ids[i] == S.ex && n > 1) ? 0.3f * w[i] : w[i];   /* rather a new one */
    float r = rnd() * sum;
    int pick = ids[n - 1];
    for (int i = 0; i < n; i++) {
        r -= (ids[i] == S.ex && n > 1) ? 0.3f * w[i] : w[i];
        if (r <= 0) { pick = ids[i]; break; }
    }
    S.ex = pick;
    if (S.state == ST_TALK) S.ex_next = S.t + frand(2.5f, 5.0f);
    else if (S.state == ST_LISTEN) S.ex_next = S.t + frand(2.0f, 4.5f);
    else S.ex_next = S.t + frand(5.0f, 11.0f);
}

/** The eye, brow and mouth pictures for this frame. Pictures a clip sets itself (CH_*_PIC >= 0) win;
 *  then blinks, wide eyes and the lids; then the expression. */
static void face(float dt)
{
    (void)dt;
    float *v = S.out.v;
    pick_expression();
    /* a new face appears while the eyes are shut (he blinks for it), like in the cartoon: the eyes never
     * teleport. A strong moment (peak: terror, shout, shock) changes at once. */
    if (S.ex_shown < 0) S.ex_shown = S.ex;
    if (S.ex != S.ex_shown) {
        const float lid_now = 0.5f * (v[CH_LID_L] + v[CH_LID_R]);
        if (S.ex_wait_t <= 0) S.ex_wait_t = S.t;
        if (lid_now > 0.6f || S.t - S.ex_wait_t > FACE_SWAP_MAX_S) { S.ex_shown = S.ex; S.ex_wait_t = 0; }
        else if (S.blink_t < 0) S.blink_t = S.t;          /* blink now: the new face comes behind it */
    } else S.ex_wait_t = 0;
    const int ex = (S.peak_until > S.t) ? S.peak : S.ex_shown;
    const ch_expr_t *x = ch_expr(ex);
    int eye = (int)v[CH_EYE_PIC], brow = (int)v[CH_BROW_PIC], mouth = (int)v[CH_MOUTH_PIC];
    if (S.peak_until > S.t) eye = brow = mouth = -1;                 /* the scream / shout beats the clip's face */
    const float lid = 0.5f * (v[CH_LID_L] + v[CH_LID_R]);

    if (eye < 0) {
        eye = x->eye;
        if (lid > 0.85f) eye = FACE_EYE_CLOSED;                                   /* blink, sleep */
        else if (v[CH_WIDE] > 0.3f && lid < 0.7f && eye != FACE_EYE_RING) eye = FACE_EYE_OPEN;   /* startle, food */
        else if (eye == FACE_EYE_DOT && lid > 0.45f) eye = v[CH_SMILE] > 0.6f ? FACE_EYE_HAPPY : FACE_EYE_HALF;
        else if (S.act && v[CH_SMILE] > 0.6f && lid > 0.45f) eye = FACE_EYE_HAPPY;   /* a laugh clip */
    }

    if (brow < 0) {
        brow = x->brow;
        if (S.act) {                                     /* a clip that moves the brows a lot wins */
            const float bl = v[CH_BROW_L], br = v[CH_BROW_R];
            if (v[CH_BROW_UP] > 0.55f) brow = FACE_BROW_UP;
            else if ((bl > 0.25f && br < -0.25f) || (bl < -0.25f && br > 0.25f)) brow = FACE_BROW_ONE;
            else if (bl + br > 1.0f) brow = FACE_BROW_ANGRY;
            else if (bl + br < -1.0f) brow = FACE_BROW_WORRIED;
        }
        /* a stressed word, or "mm!" while listening: the brows jump up */
        if (brow == FACE_BROW_NORMAL && (S.emph > 0.3f || (S.state == ST_LISTEN && S.t - S.nod_t < 0.35f)))
            brow = FACE_BROW_UP;
    }

    if (mouth < 0) {
        const float open = v[CH_MOUTH];
        const int kind = (int)v[CH_MOUTH_KIND];
        if (S.state == ST_TALK && S.talk_m > 0.08f) {                 /* speaking: the face's own mouths */
            int slot = (kind == VIS_O || kind == VIS_U) ? TALK_O : S.talk_m < 0.4f ? TALK_SMALL : S.talk_m < 0.7f ? TALK_MID : TALK_BIG;
            mouth = x->talk[slot];
        } else if (open > 0.12f && S.peak_until <= S.t) {             /* a clip opens the mouth */
            if (kind == VIS_O || kind == VIS_U) mouth = FACE_MOUTH_O;
            else if (kind == VIS_TEETH) mouth = FACE_MOUTH_TEETH;
            else if (kind == VIS_POUT) mouth = FACE_MOUTH_POUT;
            else if (kind == VIS_CHEW) mouth = open > 0.4f ? FACE_MOUTH_HALF : FACE_MOUTH_SMILE;
            else if (kind == VIS_LAUGH || open > 0.6f) mouth = (v[CH_SMILE] > 0.5f && open < 0.85f) ? FACE_MOUTH_SMILE : FACE_MOUTH_OPEN;
            else if (v[CH_SMILE] < -0.5f) mouth = open < 0.4f ? FACE_MOUTH_WAVY : FACE_MOUTH_OPEN;   /* sobbing */
            else mouth = v[CH_SMILE] > 0.5f ? FACE_MOUTH_SMILE : FACE_MOUTH_HALF;
        } else {
            mouth = x->rest;
            if (S.act && (mouth == FACE_MOUTH_CLOSED || mouth == FACE_MOUTH_FLAT)) {   /* a clip that smiles / frowns */
                if (v[CH_SMILE] > 0.75f) mouth = FACE_MOUTH_SMILE;
                else if (v[CH_SMILE] < -0.6f) mouth = FACE_MOUTH_FROWN;
            }
        }
    }

    v[CH_EYE_PIC] = (float)eye;
    v[CH_BROW_PIC] = (float)brow;
    v[CH_MOUTH_PIC] = (float)mouth;
}

int ch_expression(void) { return (S.peak_until > S.t) ? S.peak : S.ex; }
const char *ch_expression_name(void) { return ch_expr_name(ch_expression()); }

static float smooth01(float x) { x = clamp01(x); return x * x * (3 - 2 * x); }

/** Listening: he follows the child's voice (leans in, ears up, eyes on the child), nods at the pauses,
 *  cups his ear when the voice is soft, and waits with a "你说呀?" lean when nobody talks. Additive. */
static void listening(float dt, float *v)
{
    const float t = S.t;
    const float target = t - S.hear_t < 0.4f ? S.hear : 0;          /* no fresh level: silence */
    S.hear_s += (target - S.hear_s) * (1 - expf(-(target > S.hear_s ? 12.0f : 3.0f) * dt));
    if (S.state != ST_LISTEN) { S.voice_on = 0; return; }

    const float k = S.hear_s;
    const int on = k > 0.12f;
    if (on) {
        if (!S.voice_on) { S.voice_on = 1; S.voice_start = t; }
        S.voice_last = t;
        S.soft = k < 0.3f ? S.soft + dt : 0;
    } else if (S.voice_on && t - S.voice_last > 0.45f) {           /* the child pauses: "mm-hmm" */
        S.voice_on = 0;
        if (S.voice_last - S.voice_start > 0.8f && t - S.nod_t > 1.0f) S.nod_t = t;
    }
    if (S.soft > 1.5f && !S.cup_done && !S.act) {                  /* "a bit louder?": hand to the ear */
        S.cup_done = 1;
        play_p(ACT_CUP_EAR, PRIO_OWN);
    }

    /* the body follows the voice */
    v[CH_R(J_CHEST, 0)] += 0.07f * k;
    v[CH_R(J_HEAD, 0)] += 0.05f * k;
    v[CH_R(J_EAR_L, 2)] += 0.2f * k;
    v[CH_R(J_EAR_R, 2)] -= 0.2f * k;
    if (on) { S.gaze_tx *= 0.5f; S.gaze_ty = 0.05f; }               /* eyes on the child */

    /* nobody talks: after 4 s he leans in, brows up ("你说呀?"); after 10 s a patient sway, glances */
    const float quiet = t - (S.voice_last > S.listen_t ? S.voice_last : S.listen_t);
    if (!on) {
        const float w2 = smooth01((quiet - 10.0f) / 2.0f), w1 = smooth01((quiet - 4.0f) / 1.5f) * (1 - w2);
        v[CH_R(J_CHEST, 0)] += 0.06f * w1;
        v[CH_R(J_HEAD, 0)] += 0.04f * w1;
        v[CH_R(J_HEAD, 2)] -= 0.3f * w1;
        v[CH_BROW_UP] += 0.5f * w1;
        v[CH_R(J_HEAD, 1)] += 0.18f * w2 * sinf(t * 0.7f);
        v[CH_GAZE_X] += 0.4f * w2 * sinf(t * 0.7f + 0.5f);
    }
}

static void procedural(float dt)
{
    ch_pose_t *p = &S.out;
    float *v = p->v;
    const float t = S.t;

    /* breathing: period by state and feeling */
    float period = 3.4f;
    if (S.emo == EMO_SCARED) period = 1.3f;
    else if (S.emo == EMO_EXCITED || S.emo == EMO_ANGRY) period = 2.0f;
    S.breath += dt / period;
    float br = sinf(S.breath * TWO_PI_F);
    v[CH_R(J_CHEST, 0)] += 0.015f * br;
    v[CH_R(J_HEAD, 0)] += 0.02f * br;
    v[CH_R(J_UAL, 2)] += 0.03f * br;
    v[CH_R(J_UAR, 2)] -= 0.03f * br;
    v[CH_SY] += 0.012f * br;

    /* a new state: a small breath in first (0.25 s), so the change has a beginning */
    {
        const float ka = (t - S.antic_t) / 0.25f;
        if (ka >= 0 && ka < 1) {
            const float a = sinf(3.14159f * ka);
            v[CH_R(J_CHEST, 0)] -= 0.04f * a;
            v[CH_SY] += 0.015f * a;
            v[CH_BROW_UP] += 0.25f * a;
        }
    }

    /* blinks: kind and pace by mood */
    {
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
    /* alone, the head follows the eyes; it fades in / out (it turned his head in one frame when a move ended) */
    S.look_w += ((S.state == ST_IDLE && !S.act ? 1.0f : 0.0f) - S.look_w) * (1 - expf(-dt / 0.25f));
    if (S.look_w > 0.001f) {
        v[CH_R(J_NECK, 1)] += 0.3f * S.gaze_x * S.look_w;
        v[CH_R(J_HEAD, 1)] += 0.35f * S.gaze_x * S.look_w;
        v[CH_R(J_HEAD, 0)] -= 0.15f * S.gaze_y * S.look_w;
    }

    /* "mm-hmm" while listening */
    float kn = t - S.nod_t;
    if (S.state == ST_LISTEN && kn >= 0 && kn < 0.4f) v[CH_R(J_HEAD, 0)] += 0.12f * sinf(3.14159f * kn / 0.4f);

    listening(dt, v);

    /* "got it": the child finished; a clear nod, brows up, a little smile */
    float ka = t - S.ack_t;
    if (ka >= 0 && ka < 0.7f) {
        const float k = sinf(3.14159f * ka / 0.7f);
        v[CH_R(J_HEAD, 0)] += 0.2f * k;
        v[CH_BROW_UP] += 0.6f * k;
        v[CH_SMILE] += 0.3f * k;
    }

    /* the mouth always talks: while his voice is on, the speech owns the mouth; a move (yawn, laugh, cry)
     * keeps its body, eyes and brows, and gets its mouth back in the pauses */
    {
        const int fed = t - S.loud_t < 3.0f;                         /* the speaker sends his loudness */
        const int speaking = S.state == ST_TALK && (!fed || t - S.voice_t < 0.35f);
        S.speak_w += ((speaking ? 1.0f : 0.0f) - S.speak_w) * (1 - expf(-dt / (speaking ? 0.06f : 0.2f)));
        if (S.speak_w > 0.01f) {
            v[CH_MOUTH] *= 1 - S.speak_w;
            v[CH_R(J_JAW, 0)] *= 1 - S.speak_w;
            if (S.speak_w > 0.5f) { v[CH_MOUTH_KIND] = VIS_REST; v[CH_MOUTH_PIC] = -1; }
        }
    }

    /* the mouth follows the voice */
    if (S.state == ST_TALK) {
        static const uint8_t kinds[] = { VIS_A, VIS_O, VIS_E, VIS_A, VIS_U, VIS_A };
        if (t - S.loud_t < 3.0f) {                                    /* the speaker sends how loud he is: the mouth follows his real voice */
            const float l = S.loud < 0.05f ? 0 : S.loud;              /* a pause in the sentence: mouth shut */
            if (l > S.lip + 0.15f) S.lip_kind = kinds[(int)(rnd() * 6) % 6];   /* a new syllable, a new shape */
            if (l > S.lip) S.lip = l;
        } else if (t - S.last_voice > 0.4f) {                         /* no timing at all: made-up syllables */
            if (t >= S.next_syll) {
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
        /* calm: a normal mouth (1.0): states fade to calm after ~5 s, so a smaller calm mouth made long
         * replies look slower and slower */
        case EMO_SLEEPY: case EMO_SHY: case EMO_SAD: size = 0.85f; break;   /* a mood changes the shape, not whether it talks */
        default: break;
        }
        if (S.dr[DR_SLEEPY] > 0.6f) size *= 1.0f - 0.3f * (S.dr[DR_SLEEPY] - 0.6f);   /* a sleepy mumble */
        if (size < 0.8f) size = 0.8f;
        float m = clamp01(S.lip * size);
        S.talk_m = m;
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
        S.talk_m = 0;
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

    face(dt);
}

void ch_tick(float dt)
{
    if (dt < 0) dt = 0;
    if (dt > 0.25f) dt = 0.25f;                          /* real time even at ~10 fps (0.1 played him slow) */
    S.t += dt;
    if (S.feel_wait >= 0 && S.t - S.feel_t >= STATE_MIN_S) feel_now(S.feel_wait);
    /* a state's move waiting for the playing one; never cuts the cake scene (it came after: the excited
     * hop ended the cake early, 2026-12-19): it waits for its end */
    if (S.pend_act != ACT_NONE && (!S.act || S.act_ending || S.t >= S.pend_until) &&
        !(S.act && S.act_prio == PRIO_KEEP && !S.act_ending))
        play_now(S.pend_act, PRIO_FEEL);
    director(dt);
    compose(dt);
    procedural(dt);
}

const ch_pose_t *ch_pose(void) { return &S.out; }

/* ------------------------------------------------------------------ names */

const char *ch_state_name(ch_state_t s)
{
    static const char *n[ST_COUNT] = { "idle", "listen", "think", "talk" };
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
    if (S.act) snprintf(buf, n, "%s/%s [%s] %s", ch_state_name(S.state), ch_emotion_name(S.emo), ch_expression_name(), S.act->name);
    else snprintf(buf, n, "%s/%s [%s]", ch_state_name(S.state), ch_emotion_name(S.emo), ch_expression_name());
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
    static const char *n[EV_COUNT] = { "none", "bored", "hungry", "hello", "food",
                                       "cake", "cake_full" };
    return (e >= 0 && e < EV_COUNT) ? n[e] : "?";
}

void ch_describe_drives(char *buf, int n)
{
    snprintf(buf, n, "Z%d H%d B%d F%d J%d", (int)(S.dr[DR_SLEEPY] * 99), (int)(S.dr[DR_HUNGRY] * 99),
             (int)(S.dr[DR_BORED] * 99), (int)(S.dr[DR_FEAR] * 99), (int)(S.dr[DR_JOY] * 99));
}
