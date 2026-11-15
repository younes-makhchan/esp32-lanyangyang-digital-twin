#pragma once

/*
 * Clips: little keyframed performances. A clip is a list of keys grouped by channel, each key
 * (channel, time, value, ease). The segment that ends at a key uses that key's ease; before a
 * channel's first key its first value holds. Channels a clip never mentions are left alone, so a
 * clip can move only the head, or only the face.
 *
 * Eases (feel): SMOOTH = ease in and out; LIN; HOLD = freeze, then jump at the key; SNAP = fast
 * start, soft landing; SPRING = overshoots and settles (cartoon); ANTIC = a small move the other
 * way first, then goes with overshoot (anticipation).
 */
#include <stdint.h>
#include "pose.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { E_SMOOTH, E_LIN, E_HOLD, E_SNAP, E_SPRING, E_ANTIC } ch_ease_t;

typedef struct {
    uint8_t ch, ease;
    float   t, v;
} ch_key_t;

typedef struct {
    const char     *name;
    float           dur;            /* seconds */
    uint8_t         loop;           /* 1 = repeats */
    const ch_key_t *keys;
    uint16_t        nkeys;
} ch_clip_t;

/** Evaluate the clip at time t (seconds since it started) into @p out, blended with weight w. */
void ch_clip_eval(const ch_clip_t *c, float t, ch_pose_t *out, float w);

/** The ease curve, 0..1 -> about 0..1. */
float ch_ease(ch_ease_t e, float u);

/* ---- the library (clips.c) ---- */

/** Loops under each state; NULL = none. emotion picks a flavour for TALK/IDLE. */
const ch_clip_t *ch_clip_base(int state, int emotion);

/** The one-shot scene for an action, NULL = none yet. */
const ch_clip_t *ch_clip_action(int action);

#ifdef __cplusplus
}
#endif
