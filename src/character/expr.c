#include "expr.h"
#include "character.h"
#include "pose.h"

#include <stddef.h>

#define E(n) FACE_EYE_##n
#define B(n) FACE_BROW_##n
#define M(n) FACE_MOUTH_##n

/* reference in reactions/ after each line */
static const ch_expr_t s_expr[EX_COUNT] = {
    /* name        eye         brow          rest       talk: small     mid        big        o          gesture */
    [EX_CALM]     = { "calm",     E(DOT),     B(NORMAL),  M(CLOSED), { M(HALF),   M(OPEN),   M(OPEN),   M(O) },    ACT_NONE  },  /* talking/05 */
    [EX_CONTENT]  = { "content",  E(DOT),     B(NORMAL),  M(SMILE),  { M(HALF),   M(OPEN),   M(OPEN),   M(O) },    ACT_NONE  },  /* talking/06 */
    [EX_LISTEN]   = { "listen",   E(DOT),     B(NORMAL),  M(CLOSED), { M(HALF),   M(OPEN),   M(OPEN),   M(O) },    ACT_CHIN  },  /* idle-listening/03 */
    [EX_CURIOUS]  = { "curious",  E(DOT),     B(UP),      M(O),      { M(HALF),   M(O),      M(OPEN),   M(O) },    ACT_CHIN  },  /* idle-listening/01, talking/04 */
    [EX_HAPPY]    = { "happy",    E(DOT),     B(NORMAL),  M(SMILE),  { M(SMILE),  M(OPEN),   M(OPEN),   M(O) },    ACT_NONE  },  /* talking/07, idle-listening/02 */
    [EX_GRIN]     = { "grin",     E(DOT),     B(UP),      M(GRIN),   { M(GRIN),   M(OPEN),   M(GRIN),   M(O) },    ACT_FIST  },  /* talking/08 */
    [EX_LAUGH]    = { "laugh",    E(HAPPY),   B(NORMAL),  M(SMILE),  { M(OPEN),   M(OPEN),   M(OPEN),   M(O) },    ACT_NONE  },  /* happy/01, 02, 03 */
    [EX_SPARKLE]  = { "sparkle",  E(OPEN),    B(UP),      M(GRIN),   { M(OPEN),   M(OPEN),   M(OPEN),   M(O) },    ACT_FIST  },  /* happy/04 */
    [EX_SMUG]     = { "smug",     E(HALF),    B(ONE),     M(SMILE),  { M(GRIN),   M(HALF),   M(OPEN),   M(O) },    ACT_FIST  },
    [EX_PROUD]    = { "proud",    E(HAPPY),   B(ANGRY),   M(GRIN),   { M(GRIN),   M(OPEN),   M(OPEN),   M(O) },    ACT_FIST  },  /* talking/01 */
    [EX_SHY]      = { "shy",      E(HAPPY),   B(WORRIED), M(SMILE),  { M(HALF),   M(POUT),   M(HALF),   M(O) },    ACT_PLEAD },
    [EX_WORRIED]  = { "worried",  E(DOT),     B(WORRIED), M(FROWN),  { M(HALF),   M(HALF),   M(OPEN),   M(O) },    ACT_PLEAD },  /* upset/01 */
    [EX_SAD]      = { "sad",      E(DOT),     B(WORRIED), M(WAVY),   { M(WAVY),   M(HALF),   M(OPEN),   M(O) },    ACT_PLEAD },  /* sad/01 */
    [EX_PLEAD]    = { "plead",    E(DOT),     B(WORRIED), M(POUT),   { M(HALF),   M(O),      M(OPEN),   M(O) },    ACT_PLEAD },  /* talking/02, 09, 10 */
    [EX_CRY]      = { "cry",      E(SQUEEZE), B(WORRIED), M(WAVY),   { M(WAVY),   M(OPEN),   M(OPEN),   M(O) },    ACT_NONE  },  /* sad/02, sad-pain/01, 02 */
    [EX_SHOCKED]  = { "shocked",  E(OPEN),    B(UP),      M(O),      { M(O),      M(OPEN),   M(OPEN),   M(O) },    ACT_NONE  },  /* shocked/01 */
    [EX_SCARED]   = { "scared",   E(OPEN),    B(WORRIED), M(TEETH),  { M(TEETH),  M(O),      M(OPEN),   M(O) },    ACT_NONE  },  /* teeth/01 */
    [EX_TERROR]   = { "terror",   E(RING),    B(UP),      M(SCREAM), { M(SCREAM), M(SCREAM), M(SCREAM), M(SCREAM) }, ACT_NONE },  /* scream/01 */
    [EX_ANNOYED]  = { "annoyed",  E(DOT),     B(ANGRY),   M(FROWN),  { M(HALF),   M(TEETH),  M(OPEN),   M(O) },    ACT_NONE  },
    [EX_ANGRY]    = { "angry",    E(DOT),     B(ANGRY),   M(TEETH),  { M(TEETH),  M(OPEN),   M(TEETH),  M(O) },    ACT_FIST  },  /* angry/04, 01 */
    [EX_FURIOUS]  = { "furious",  E(SQUEEZE), B(ANGRY),   M(TEETH),  { M(TEETH),  M(SCREAM), M(SCREAM), M(SCREAM) }, ACT_FIST },  /* angry/03 */
    [EX_SHOUT]    = { "shout",    E(SQUEEZE), B(ANGRY),   M(SCREAM), { M(SCREAM), M(SCREAM), M(SCREAM), M(SCREAM) }, ACT_NONE },  /* angry/02 */
    [EX_GRUMPY]   = { "grumpy",   E(HALF),    B(ANGRY),   M(FLAT),   { M(HALF),   M(HALF),   M(OPEN),   M(O) },    ACT_NONE  },
    [EX_SLEEPY]   = { "sleepy",   E(HALF),    B(NORMAL),  M(FLAT),   { M(HALF),   M(HALF),   M(O),      M(O) },    ACT_NONE  },
    [EX_BORED]    = { "bored",    E(HALF),    B(NORMAL),  M(FLAT),   { M(HALF),   M(HALF),   M(OPEN),   M(O) },    ACT_NONE  },  /* bored/01, upset/02 */
    [EX_CONFUSED] = { "confused", E(DOT),     B(ONE),     M(POUT),   { M(HALF),   M(O),      M(OPEN),   M(O) },    ACT_CHIN  },  /* confused/01 */
};

const ch_expr_t *ch_expr(int id) { return (id >= 0 && id < EX_COUNT) ? &s_expr[id] : &s_expr[EX_CALM]; }
const char *ch_expr_name(int id) { return ch_expr(id)->name; }

/* 1 = a little, 2 = quite, 3 = very (the phone sends 0.35 / 0.65 / 0.95; it fades with time) */
static int level(float i) { return i >= 0.8f ? 3 : i >= 0.5f ? 2 : i > 0.05f ? 1 : 0; }

int ch_expr_candidates(int state, int emotion, float intensity, const float *dr,
                       uint8_t *ids, float *w, int max)
{
    int n = 0;
#define ADD(id, weight) do { if (n < max) { ids[n] = (uint8_t)(id); w[n++] = (weight); } } while (0)
    const int lvl = level(intensity);
    const float sleepy = dr[DR_SLEEPY], bored = dr[DR_BORED], fear = dr[DR_FEAR], joy = dr[DR_JOY];


    /* fear he still carries wins over a calm or mild mood */
    if (emotion != EMO_SCARED && fear > 0.5f && lvl < 2) { emotion = EMO_SCARED; intensity = fear; }

    if (lvl == 0 || emotion == EMO_CALM) {
        if (state == ST_THINK) { ADD(EX_CONFUSED, 2); ADD(EX_CURIOUS, 1); return n; }
        if (sleepy > 0.65f && state != ST_TALK) { ADD(EX_SLEEPY, 3); ADD(EX_BORED, 1); return n; }
        if (state == ST_IDLE && bored > 0.5f) { ADD(EX_BORED, 3); ADD(EX_CALM, 1); return n; }
        if (state == ST_LISTEN) { ADD(EX_LISTEN, 3); ADD(EX_CURIOUS, 1.5f); ADD(EX_CONTENT, 1 + 2 * joy); return n; }
        ADD(EX_CALM, 2); ADD(EX_CONTENT, 1 + 3 * joy);
        return n;
    }

    switch (emotion) {
    case EMO_HAPPY:
        if (lvl == 1)      { ADD(EX_CONTENT, 2); ADD(EX_HAPPY, 1); }
        else if (lvl == 2) { ADD(EX_HAPPY, 2); ADD(EX_GRIN, 1); ADD(EX_CONTENT, 1); }
        else               { ADD(EX_LAUGH, 2); ADD(EX_GRIN, 1); ADD(EX_SPARKLE, 1); }
        break;
    case EMO_EXCITED:      ADD(EX_GRIN, 2); ADD(EX_HAPPY, 1); ADD(EX_LAUGH, lvl >= 2 ? 1 : 0.3f); break;   /* big eyes: the first 0.8 s (peak) */
    case EMO_SAD:
        if (lvl == 1)      { ADD(EX_WORRIED, 2); ADD(EX_SAD, 1); }
        else if (lvl == 2) { ADD(EX_SAD, 2); ADD(EX_PLEAD, 1.5f); }
        else               { ADD(EX_CRY, 2); ADD(EX_SAD, 1); }
        break;
    case EMO_SCARED:
        if (lvl == 1)      { ADD(EX_WORRIED, 1); ADD(EX_SHOCKED, 1); }
        else if (lvl == 2) { ADD(EX_SCARED, 2); ADD(EX_SHOCKED, 1); }
        else               { ADD(EX_SCARED, 2); ADD(EX_TERROR, 1); }
        break;
    case EMO_ANGRY:
        if (lvl == 1)      { if (sleepy > 0.35f) ADD(EX_GRUMPY, 2); ADD(EX_ANNOYED, 2); }
        else if (lvl == 2) { ADD(EX_ANGRY, 2); ADD(EX_ANNOYED, 1); }
        else               { ADD(EX_FURIOUS, 2); ADD(EX_ANGRY, 1); }
        break;
    case EMO_SHY:          ADD(EX_SHY, 3); if (lvl < 3) ADD(EX_CONTENT, 1); break;
    case EMO_SMUG:
        if (lvl < 3)       { ADD(EX_SMUG, 2); ADD(EX_CONTENT, 1); }
        else               { ADD(EX_PROUD, 2); ADD(EX_SMUG, 1); ADD(EX_GRIN, 1); }
        break;
    case EMO_SLEEPY:       ADD(EX_SLEEPY, 3); ADD(EX_BORED, 1); break;
    default:               ADD(EX_CALM, 1); break;
    }
    return n;
#undef ADD
}
