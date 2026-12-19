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
    SHEEP_IDLE,         /* lazy life: breathes, looks around, blinks, little scenes (yawn, hum, belly rub...) */
    SHEEP_LISTEN,       /* leans in, head tilted, nods "mm-hmm" (sheep_nod) */
    SHEEP_TALK,         /* mouth follows the voice; how he talks depends on the emotion */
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
/** How he is, one name from the agent's list (character.h ch_feel): calm, happy, laughing, ... */
bool sheep_feel(const char *name);

/** @brief Play a scene now: yawn startle wake scratch-head belly-rub wave hide laugh shy eat stomp lick
 *  shiver look-around hum nod head-shake sigh stretch jump cry cheer. false = unknown. */
bool sheep_action(const char *name);

/** @brief React to what the child is saying: drool scared giggle worried question surprise love. */
bool sheep_react(const char *name);

/** @brief One "mm-hmm" nod (while listening: the child's words are coming in). */
void sheep_nod(void);

/** @brief Listening: the child's voice level 0..1 (~10 a second); he leans in and nods at the pauses. */
void sheep_hear(float level);
/** @brief What the child is talking about: happy funny sad scary food wow question. false = unknown. */
bool sheep_cue(const char *name);
/** @brief The child finished speaking: a "got it" nod. */
void sheep_heard(void);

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

/** The board's button: a cake falls from the sky, he catches it and eats it (the phone hears "cake"). */
void sheep_cake(void);
void sheep_cake_story(void);   /* the app's cake mode: the longer scene timed to his voice */

/** @brief His state name ("idle", "sleep"...) and drives 0..1: sleepy hungry bored fear joy. */
const char *sheep_status(float drives[5]);

/** @brief What he did by himself lately, comma-separated, newest first ("belly-rub,yawn"; "" when
 *  nothing): see ch_alone_deeds(). */
void sheep_alone_deeds(char *buf, size_t len);

/** @brief Next thing he did by himself for the phone ("bored" "hungry" "hello" "food" "cake"
 *  "cake_full"), NULL when there is none. */
const char *sheep_poll_event(void);

/** @brief Show whether the phone is connected (a small dot in the corner). */
void sheep_set_link(bool connected);

/** Called on a tap. Return true when it was handled (sent to the phone); false plays the next test scene. */
typedef bool (*sheep_tap_cb_t)(void);
void sheep_set_tap_handler(sheep_tap_cb_t cb);

/** @brief Build the model and the screen. Returns the screen so the launcher can load it. */
lv_obj_t *sheep_init(void);

/** @brief Start the animation. Call right before loading the screen. */
void sheep_start(void);

/** @brief Stop the animation (screen left): no CPU is used while stopped. */
void sheep_stop(void);
