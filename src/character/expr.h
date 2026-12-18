#pragma once

/*
 * Expressions: whole faces like the cartoon's (reactions/<folder>/ are the references). An expression is
 * eyes + brows + the mouth he keeps when quiet + the mouths he talks with + a hand gesture he likes.
 * The mood (emotion, level, state, drives) gives a few candidate expressions; the character picks
 * one, holds it a few seconds, then picks again, so the face is never frozen in one look.
 * Pure data and choice, no timing: character.c does the timing and the final face.
 */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    EX_CALM, EX_CONTENT, EX_LISTEN, EX_CURIOUS,
    EX_HAPPY, EX_GRIN, EX_LAUGH, EX_SPARKLE,
    EX_SMUG, EX_PROUD, EX_SHY,
    EX_WORRIED, EX_SAD, EX_PLEAD, EX_CRY,
    EX_SHOCKED, EX_SCARED, EX_TERROR,
    EX_ANNOYED, EX_ANGRY, EX_FURIOUS, EX_SHOUT, EX_GRUMPY,
    EX_SLEEPY, EX_BORED, EX_CONFUSED,
    EX_COUNT
} ch_expr_id_t;

/** Talking mouths by syllable: small, medium, big, and for "o"/"u" sounds. */
enum { TALK_SMALL, TALK_MID, TALK_BIG, TALK_O, TALK_SLOTS };

typedef struct {
    const char *name;
    int8_t  eye, brow;              /* FACE_EYE_* / FACE_BROW_* (pose.h) */
    int8_t  rest;                   /* FACE_MOUTH_* when not speaking */
    int8_t  talk[TALK_SLOTS];       /* FACE_MOUTH_* while speaking */
    uint8_t gesture;                /* ch_action_t he may do while talking in this face, ACT_NONE = none */
} ch_expr_t;

const ch_expr_t *ch_expr(int id);
const char *ch_expr_name(int id);

/** The faces that fit this mood, with weights. Returns how many (at most @p max).
 *  drives: the DR_* array (character.h). */
int ch_expr_candidates(int state, int emotion, float intensity, const float *drives,
                       uint8_t *ids, float *weights, int max);

#ifdef __cplusplus
}
#endif
