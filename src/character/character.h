#pragma once

/*
 * The living character: what he is doing (state), how he feels (emotion), the little scenes he
 * plays (actions), and everything that keeps him alive in between (breathing, blinking, looking
 * around). Pure C, no platform code: the same module runs on the board and in tools/preview.
 *
 * Every frame: ch_tick(dt) then ch_pose() -> the model glue poses the bones and picks the face.
 * Events come from the phone (src/phone_link.cpp) or from touch.
 */
#include <stdbool.h>
#include "pose.h"

#ifdef __cplusplus
extern "C" {
#endif

/** What he is doing. */
typedef enum { ST_IDLE, ST_LISTEN, ST_THINK, ST_TALK, ST_SLEEP, ST_HAPPY, ST_COUNT } ch_state_t;

/** How he feels (kind) - the intensity is a separate 0..1. */
typedef enum {
    EMO_CALM,       /* lazy, content: the default 懒羊羊 */
    EMO_HAPPY,
    EMO_EXCITED,
    EMO_ANGRY,      /* complaining, grumpy, shouting */
    EMO_SCARED,     /* 灰太狼! */
    EMO_SAD,        /* whiny, tearful */
    EMO_SHY,        /* praised: blush, looks away */
    EMO_SMUG,       /* proud, 得意 */
    EMO_SLEEPY,
    EMO_COUNT
} ch_emotion_t;

/** One-shot scenes (play once on top of the state). */
typedef enum {
    ACT_NONE,
    ACT_YAWN,           /* big lazy yawn and stretch */
    ACT_STARTLE,        /* jumps, eyes wide, "!" */
    ACT_WAKE,           /* woken up: jerk, look around, rub eyes */
    ACT_SCRATCH_HEAD,   /* confused: hand to head, head tilt, "?" */
    ACT_BELLY_RUB,      /* mmm, cake: rubs the belly, licks lips, drools */
    ACT_WAVE,           /* hi! */
    ACT_HIDE,           /* scared: hands over the eyes, shrinks, peeks */
    ACT_LAUGH,          /* belly laugh, leans back */
    ACT_SHY,            /* blush, looks away, rubs the back of the head */
    ACT_EAT,            /* chews something, happy */
    ACT_DOZE,           /* nods off for a few seconds and jerks awake */
    ACT_STOMP,          /* angry: stamps, arms out */
    ACT_POINT,          /* points at you */
    ACT_LICK,           /* licks lips, drool */
    ACT_SHIVER,         /* trembles, hugs himself, looks around */
    ACT_LOOK_AROUND,    /* bored: looks left, right, sighs */
    ACT_HUM,            /* sways, head bobs, ♪ */
    ACT_CHIN_TAP,       /* thinking: looks up, taps chin */
    ACT_NOD,            /* one "mm-hmm" */
    ACT_HEAD_SHAKE,     /* no no no */
    ACT_SIGH,
    ACT_STRETCH,
    ACT_JUMP,           /* surprise/joy jump */
    ACT_CRY,
    ACT_CHEER,          /* arms up, hop */
    ACT_FLINCH,         /* tapped: a small flinch, looks at you */
    ACT_COUNT
} ch_action_t;

/** Reactions to what the child is saying (from the phone's keyword spotting). */
typedef enum { RE_DROOL, RE_SCARED, RE_GIGGLE, RE_WORRIED, RE_QUESTION, RE_SURPRISE, RE_LOVE, RE_DISGUST, RE_COUNT } ch_react_t;

void ch_init(void);
void ch_tick(float dt);
const ch_pose_t *ch_pose(void);

void       ch_set_state(ch_state_t s);
ch_state_t ch_state(void);
void       ch_set_emotion(ch_emotion_t e, float intensity);
ch_emotion_t ch_emotion(void);
float      ch_intensity(void);
void       ch_action(ch_action_t a);        /* play a scene now (replaces the one playing) */
bool       ch_action_playing(void);
void       ch_react(ch_react_t r);
void       ch_viseme(ch_viseme_t v, float size);   /* the voice starts a sound; size 0..1 */
void       ch_word(float loud);             /* the voice starts a word; loud 0..1, or -1 = unknown */
void       ch_loud(float level);            /* the voice's loudness right now, 0..1 */
void       ch_nod(void);                    /* the child's words are arriving */
void       ch_tap(void);                    /* the body was touched */

/** Names for the scene-test screen and logs. */
const char *ch_state_name(ch_state_t s);
const char *ch_emotion_name(ch_emotion_t e);
const char *ch_action_name(ch_action_t a);
/** What is playing: "idle/calm yawn" etc. */
void ch_describe(char *buf, int n);

/** How often the idle scenes play (seconds between them); the default is 9..22. */
void ch_set_idle_interval(float min_s, float max_s);

/* ------------------------------------------------------------------ drives: his inner life
 * Needs that grow with time and change with events, and choose what he does on his own:
 *   sleepy - grows while awake (fast when alone and bored, faster at night / after lunch / after
 *            eating), drains while asleep. High: heavy lids, yawns, dozes off even while you talk,
 *            yawns and falls asleep. Woken while still sleepy: grumpy ("啊？我没睡！").
 *   hungry - grows slowly (faster before meal times); food words make it worse and snap him awake.
 *            High: belly rubs, licking, drool; he complains (event), and it can wake him up.
 *   bored  - grows while nobody is there; looks around, sighs, finally calls the child (event).
 *   fear   - from 灰太狼 / scary words; trembles, sweats, calms down over ~25 s.
 *   joy    - play, praise, happy talk; hums, smiles, less lazy.
 */
typedef enum { DR_SLEEPY, DR_HUNGRY, DR_BORED, DR_FEAR, DR_JOY, DR_COUNT } ch_drive_t;

float       ch_drive(ch_drive_t d);
void        ch_set_drive(ch_drive_t d, float v);
const char *ch_drive_name(ch_drive_t d);

/** Local time of day, hours 0..24 (from the phone). Unknown (the default): no daily rhythm. */
void ch_set_clock(float hour);

/** Someone asks him to do something: if it takes effort and he is lazy right now, he sighs first.
 *  Eating counts as being fed. */
void ch_request(ch_action_t a);

/** Things he did by himself that the phone may want to say something about. */
typedef enum {
    EV_NONE,
    EV_ASLEEP,          /* fell asleep */
    EV_WOKE,            /* woke up by himself, rested */
    EV_WOKE_GRUMPY,     /* was woken up while still sleepy */
    EV_WOKE_HUNGRY,     /* hunger woke him up */
    EV_BORED,           /* alone too long: calls the child */
    EV_HUNGRY,          /* complains about his empty belly */
    EV_HELLO,           /* the child is back after a long time */
    EV_FOOD,            /* a food word snapped him awake */
    EV_COUNT
} ch_event_t;

/** Next queued event, EV_NONE when there is none. */
ch_event_t  ch_poll_event(void);
const char *ch_event_name(ch_event_t e);

/** Drives in short form for a debug line: "Z82 H30 B10 F0 J20". */
void ch_describe_drives(char *buf, int n);

/** Time he has been without any event, seconds (for the platform's own sleep logic). */
float ch_alone_seconds(void);

#ifdef __cplusplus
}
#endif
