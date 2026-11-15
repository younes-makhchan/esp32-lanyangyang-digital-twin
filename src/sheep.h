#pragma once

#include "lvgl.h"

/**
 * The 懒羊羊 screen: the character (src/character: states, feelings, scenes, procedural life) on the
 * converted model (src/sheep_model.cpp, src/model_data.* from scripts/glb_to_model.py), drawn by the
 * software renderer (src/render3d.cpp). Drag sideways to turn him around (he swings back to face you).
 * A tap goes to the tap handler (the phone: "start listening"); with no handler, or when it declines,
 * the tap plays the next scene of the scene test (every scene in turn, its name on top).
 * It owns one LVGL screen; the launcher loads it and draws the back button on it.
 * Call all of these with the LVGL lock held.
 */

/** States: what the character is doing. */
enum {
    SHEEP_IDLE,         /* lazy life: breathes, looks around, blinks, little scenes (yawn, hum, belly rub...), falls asleep alone */
    SHEEP_LISTEN,       /* leans in, head tilted, nods "mm-hmm" (sheep_nod) */
    SHEEP_TALK,         /* mouth follows the voice; how he talks depends on the emotion */
    SHEEP_HAPPY,        /* bounces, arms up */
    SHEEP_SLEEP,        /* eyes closed, head drops, snot bubble, Zzz */
    SHEEP_THINK,        /* looks up, taps his chin or scratches his head */
    SHEEP_STATE_COUNT
};

/** Old moods (kept for the v0 app): neutral, happy, sleepy, surprised. */
enum {
    SHEEP_MOOD_NEUTRAL,
    SHEEP_MOOD_HAPPY,
    SHEEP_MOOD_SLEEPY,
    SHEEP_MOOD_SURPRISED,
    SHEEP_MOOD_COUNT
};

void sheep_set_state(int state);
int  sheep_get_state(void);
void sheep_set_mood(int mood);

/** @brief How he feels: calm happy excited angry scared sad shy smug sleepy, intensity 0..1. false = unknown. */
bool sheep_emotion(const char *name, float intensity);

/** @brief Play a scene now: yawn startle wake scratch-head belly-rub wave hide laugh shy eat doze stomp point lick
 *  shiver look-around hum chin-tap nod head-shake sigh stretch jump cry cheer flinch. false = unknown. */
bool sheep_action(const char *name);

/** @brief React to what the child is saying: drool scared giggle worried question surprise love disgust. */
bool sheep_react(const char *name);

/** @brief One "mm-hmm" nod (while listening: the child's words are coming in). */
void sheep_nod(void);

/** @brief The voice starts a word. @p loud 0..1, or < 0 when unknown. */
void sheep_word(float loud);

/** @brief The voice starts a sound: 'a' 'o' 'e' 'i' 'u' (others = closed), size 0..1. */
void sheep_viseme(char v, float size);

/** @brief The voice's loudness now, 0..1. */
void sheep_loud(float level);

/** @brief The child asks him to do something (same names as sheep_action): lazy him may sigh first;
 *  "eat" means he is given food. false = unknown. */
bool sheep_request(const char *name);

/** @brief Local time of day in hours (0..24) for his daily rhythm (sleepy at night and after lunch). */
void sheep_set_clock(float hour);

/** @brief His state name ("idle", "sleep"...) and drives 0..1: sleepy hungry bored fear joy. */
const char *sheep_status(float drives[5]);

/** @brief Next thing he did by himself for the phone ("asleep" "woke" "woke_grumpy" "woke_hungry"
 *  "bored" "hungry" "hello" "food"), NULL when there is none. */
const char *sheep_poll_event(void);

/** @brief Show whether the phone is connected (a small dot in the corner). */
void sheep_set_link(bool connected);

/** Called on a tap; @p woke = he was asleep and the tap woke him. Return true when it was handled
 *  (sent to the phone); false plays the next test scene. */
typedef bool (*sheep_tap_cb_t)(bool woke);
void sheep_set_tap_handler(sheep_tap_cb_t cb);

/** @brief Build the model and the screen. Returns the screen so the launcher can load it. */
lv_obj_t *sheep_init(void);

/** @brief Start the animation. Call right before loading the screen. */
void sheep_start(void);

/** @brief Stop the animation (screen left): no CPU is used while stopped. */
void sheep_stop(void);
