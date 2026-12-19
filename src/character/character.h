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
typedef enum { ST_IDLE, ST_LISTEN, ST_THINK, ST_TALK, ST_COUNT } ch_state_t;   /* sleep and happy removed 2026-12-13 */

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
    ACT_STOMP,          /* angry: stamps, arms out */
    ACT_LICK,           /* licks lips, drool */
    ACT_SHIVER,         /* trembles, hugs himself, looks around */
    ACT_LOOK_AROUND,    /* bored: looks left, right, sighs */
    ACT_HUM,            /* sways, head bobs, ♪ */
    ACT_NOD,            /* one "mm-hmm" */
    ACT_HEAD_SHAKE,     /* no no no */
    ACT_SIGH,
    ACT_STRETCH,
    ACT_JUMP,           /* surprise/joy jump */
    ACT_CRY,
    ACT_CHEER,          /* arms up, hop */
    ACT_FIST,           /* talking: a determined fist pump ("I can do it!") */
    ACT_PLEAD,          /* talking: hands together at the chest (please, sorry) */
    ACT_CHIN,           /* listening / thinking: hand to the chin */
    ACT_CAKE,           /* a cake falls from the sky: he catches it, gets excited, eats it */
    /* listening: soft reactions to what the child is saying (ch_cue), and a hand behind the ear */
    ACT_CUE_HAPPY, ACT_CUE_FUNNY, ACT_CUE_SAD, ACT_CUE_SCARY, ACT_CUE_FOOD, ACT_CUE_WOW, ACT_CUE_QUESTION,
    ACT_CUP_EAR,
    ACT_SURPRISE_SMALL, /* "真的吗?!" in a conversation: shoulders and ears up, brows up, a small lean back */
    ACT_CAKE_STORY,     /* the app's cake mode: the cake scene, longer, timed to his recorded voice (cake_story.h) */
    ACT_HUNGRY,         /* the cake story: slumps, looks at his tummy, it gurgles, drools, then dreams of cake */
    ACT_COUNT
} ch_action_t;

/** Reactions to what the child is saying (from the phone's keyword spotting). */
typedef enum { RE_DROOL, RE_SCARED, RE_GIGGLE, RE_WORRIED, RE_QUESTION, RE_SURPRISE, RE_LOVE, RE_COUNT } ch_react_t;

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
void       ch_nod(void);                    /* a small "mm-hmm" nod */
void       ch_tap(void);                    /* the body was touched */

/* ---- listening: how he follows the child (only in ST_LISTEN; all soft, the agent's state wins) ---- */
/** The child's voice level right now, 0..1 (about 10 times a second while listening). He leans in and
 *  perks his ears with it, nods at the child's pauses, and with a soft voice cups his hand to his ear. */
void       ch_hear(float level);
/** What the child is talking about, from the words as they come: a soft whole-body reaction (~1.5 s)
 *  and the face for ~3 s. Does not change his emotion. */
typedef enum { CUE_HAPPY, CUE_FUNNY, CUE_SAD, CUE_SCARY, CUE_FOOD, CUE_WOW, CUE_QUESTION, CUE_COUNT } ch_cue_t;
void        ch_cue(ch_cue_t c);
const char *ch_cue_name(ch_cue_t c);         /* "happy" "funny" "sad" "scary" "food" "wow" "question" */
/** The child finished speaking: a clear "got it" nod with the brows up. */
void       ch_heard(void);

/** How he is, as the agent says it: one name from a single list (calm, happy, laughing, excited,
 *  curious, confused, surprised, crying, scared, furious, sleepy, hungry). The name holds its strength
 *  (happy / laughing): it sets the emotion and
 *  its level, and the body moment that goes with it. A few old emotion names are accepted too.
 *  Returns false for an unknown name. */
bool        ch_feel(const char *name);
/** The i-th name of that list, NULL past the end. */
const char *ch_feel_name(int i);

/** Names for the scene-test screen and logs. */
const char *ch_state_name(ch_state_t s);
const char *ch_emotion_name(ch_emotion_t e);
const char *ch_action_name(ch_action_t a);
/** The face he shows now (character/expr.h ch_expr_id_t) and its name. */
int         ch_expression(void);
const char *ch_expression_name(void);

/** What is playing: "idle/calm [calm] yawn" etc. */
void ch_describe(char *buf, int n);

/** How often the idle scenes play (seconds between them); the default is 9..22. */
void ch_set_idle_interval(float min_s, float max_s);

/* ------------------------------------------------------------------ drives: his inner life
 * Needs that grow with time and change with events, and choose what he does on his own:
 *   sleepy - grows while awake (fast when alone and bored, faster at night / after lunch / after
 *            eating), drains while asleep. High: heavy lids, yawns, nods off when left alone,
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

/** The child drops a cake from the sky (the board's button): he catches it and eats it. After a few
 *  cakes in a short time he is full (still eats it, then rubs his belly and gets sleepy). */
void ch_cake(void);
void ch_cake_story(void);    /* the app's cake mode: the story cake scene (always a whole cake, never "full") */

/** Things he did by himself that the phone may want to say something about. */
typedef enum {
    EV_NONE,
    EV_BORED,           /* alone too long: calls the child */
    EV_HUNGRY,          /* complains about his empty belly */
    EV_HELLO,           /* the child is back after a long time */
    EV_FOOD,            /* a food word snapped him awake */
    EV_CAKE,            /* the child gave him a cake (the button) */
    EV_CAKE_FULL,       /* ... but he has had a lot already: eats it anyway, belly full, sleepy */
    EV_COUNT
} ch_event_t;

/** What he did by himself in the last 3 minutes, newest first, no repeats: a move name ("yawn",
 *  "belly-rub", "hum"...) or "snack" (ate a little snack he found), "call-hungry" (rubbed his belly and
 *  called out he is hungry), "call-bored" (waved to call the child). Cleared when he starts listening:
 *  the agent is told when the conversation starts. Returns the count. */
int ch_alone_deeds(const char **out, int max);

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
