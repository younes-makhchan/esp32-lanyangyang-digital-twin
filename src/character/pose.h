#pragma once

/*
 * A pose: every number the character's body and face can take this frame. Clips, presets and the
 * procedural layer all write into one of these; the model glue turns it into bone poses and face
 * pictures. Units: radians, model units (the character is ~1.7 tall, y up, faces +z), or 0..1.
 *
 * Joint rotations: axis 0 = x = nod (+ = forward), 1 = y = turn (+ = to his left), 2 = z = tilt
 * (+ = his left side down... for the arms, + raises the LEFT arm, - raises the RIGHT arm).
 */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    J_ROOT, J_PELVIS, J_CHEST, J_NECK, J_HEAD, J_JAW,
    J_UAL, J_UAR, J_FAL, J_FAR, J_HAND_L, J_HAND_R,
    J_EAR_L, J_EAR_R, J_TAIL, J_CURL,
    J_COUNT
} ch_joint_t;

#define CH_R(j, axis) ((j) * 3 + (axis))     /* rotation channel of a joint */

enum {
    CH_ROT_END = J_COUNT * 3,
    CH_TX = CH_ROT_END, CH_TY, CH_TZ,   /* whole body offset (hop, lean), model units */
    CH_SX, CH_SY, CH_SZ,                /* whole body scale: squash (sy < 1) and stretch (sy > 1); 1 = normal */
    CH_LID_L, CH_LID_R,                 /* eyelids: 0 open .. 1 closed */
    CH_WIDE,                            /* eyes wide open (surprise, fear) 0..1 */
    CH_MOUTH,                           /* mouth open 0..1 */
    CH_SMILE,                           /* mouth corners: -1 sad .. 0 .. 1 happy */
    CH_BROW_L, CH_BROW_R,               /* brow angle: + = angry (inner end down), - = worried (inner end up) */
    CH_BROW_UP,                         /* both brows raised 0..1 (surprise) */
    CH_GAZE_X, CH_GAZE_Y,               /* where the eyes look, -1..1 (x: + = his left, y: + = up) */
    CH_BLUSH, CH_TEAR, CH_SWEAT, CH_BUBBLE, CH_DROOL,   /* 0..1 */
    CH_TREMBLE,                         /* shaking 0..1 (fear, cold, anger) */
    CH_CAKE,                            /* where the cake is: 0 above the screen, 1 in his hands, 2 at his mouth */
    CH_CAKE_SIZE,                       /* how much cake is left: 0 = none (hidden) .. 1 = whole */
    CH_MOUTH_KIND,                      /* a ch_viseme_t, held (no interpolation) */
    CH_OVERLAY,                         /* a ch_overlay_t, held */
    CH_EYE_PIC, CH_BROW_PIC, CH_MOUTH_PIC,  /* face pictures (FACE_* below), held; -1 = the expression decides */
    CH_COUNT
};

/** Channels that jump instead of blending (kinds, pictures). */
#define CH_HELD(ch) ((ch) == CH_MOUTH_KIND || (ch) == CH_OVERLAY || (ch) == CH_EYE_PIC || (ch) == CH_BROW_PIC || (ch) == CH_MOUTH_PIC)

/** The face pictures painted on the model (scripts/glb_to_model.py EYE_/BROW_/MOUTH_VARIANTS, same order). */
enum { FACE_EYE_OPEN, FACE_EYE_HALF, FACE_EYE_CLOSED, FACE_EYE_HAPPY, FACE_EYE_DOT, FACE_EYE_SQUEEZE, FACE_EYE_RING };
enum { FACE_BROW_NORMAL, FACE_BROW_ANGRY, FACE_BROW_WORRIED, FACE_BROW_UP, FACE_BROW_ONE };
enum { FACE_MOUTH_CLOSED, FACE_MOUTH_HALF, FACE_MOUTH_OPEN, FACE_MOUTH_O, FACE_MOUTH_SMILE, FACE_MOUTH_GRIN,
       FACE_MOUTH_TEETH, FACE_MOUTH_SCREAM, FACE_MOUTH_WAVY, FACE_MOUTH_FROWN, FACE_MOUTH_POUT, FACE_MOUTH_FLAT };

/** Mouth shapes on top of "how open" (CH_MOUTH). */
typedef enum {
    VIS_REST,       /* neutral: open = a plain mouth, closed = a line / a smile by CH_SMILE */
    VIS_A, VIS_O, VIS_E, VIS_U,         /* vowels (lip-sync) */
    VIS_TEETH,      /* angry: square, teeth showing */
    VIS_LICK,       /* tongue out, licking lips */
    VIS_CHEW,       /* chewing */
    VIS_LAUGH,      /* wide open laugh */
    VIS_POUT,
    VIS_COUNT
} ch_viseme_t;

/** 2D marks drawn next to the character (the platform draws them). */
typedef enum { OV_NONE, OV_ZZZ, OV_QUESTION, OV_EXCLAIM, OV_HEART, OV_NOTE, OV_ANGER, OV_SWEAT, OV_COUNT } ch_overlay_t;

typedef struct {
    float v[CH_COUNT];
} ch_pose_t;

/** The rest pose: everything 0, scale 1. */
void ch_pose_reset(ch_pose_t *p);

/** dst = dst*(1-w) + src*w for the channels in @p mask (NULL = all). mask: one byte per channel. */
void ch_pose_blend(ch_pose_t *dst, const ch_pose_t *src, const uint8_t *mask, float w);

#ifdef __cplusplus
}
#endif
