#include "clips.h"
#include "character.h"

#include <math.h>
#include <stddef.h>

/* ------------------------------------------------------------------ player */

float ch_ease(ch_ease_t e, float u)
{
    if (u <= 0) return 0;
    if (u >= 1) return 1;
    switch (e) {
    case E_LIN:    return u;
    case E_HOLD:   return 0;
    case E_SNAP:   { float k = 1 - u; return 1 - k * k * k; }
    case E_SPRING: return 1 - (1 - u) * (1 - u) * cosf(1.3f * 3.14159265f * u);
    case E_ANTIC: {
        const float a = 0.22f, back = 0.18f;
        if (u < a) { float s = u / a; return -back * (s * s * (3 - 2 * s)); }
        float v = (u - a) / (1 - a);
        return -back + (1 + back) * (1 - (1 - v) * (1 - v) * cosf(1.3f * 3.14159265f * v));
    }
    case E_SMOOTH:
    default:       return u * u * (3 - 2 * u);
    }
}

static int held_channel(int ch) { return ch == CH_MOUTH_KIND || ch == CH_OVERLAY; }

void ch_clip_eval(const ch_clip_t *c, float t, ch_pose_t *out, float w)
{
    if (!c || !c->keys || w <= 0) return;
    if (c->loop && c->dur > 0) t = fmodf(t, c->dur);
    const ch_key_t *k = c->keys;
    int i = 0, n = c->nkeys;
    while (i < n) {
        int ch = k[i].ch, j = i;
        while (j < n && k[j].ch == ch) j++;
        float v;
        if (held_channel(ch)) {                              /* the last key at or before t */
            v = k[i].v;
            for (int m = i; m < j; m++) if (k[m].t <= t) v = k[m].v;
            if (w >= 0.5f) out->v[ch] = v;
            i = j;
            continue;
        }
        if (t <= k[i].t)            v = k[i].v;
        else if (t >= k[j - 1].t)   v = k[j - 1].v;
        else {
            int m = i + 1;
            while (m < j && k[m].t <= t) m++;                /* k[m-1].t <= t < k[m].t */
            float span = k[m].t - k[m - 1].t;
            float u = span > 1e-6f ? (t - k[m - 1].t) / span : 1;
            v = k[m - 1].v + (k[m].v - k[m - 1].v) * ch_ease((ch_ease_t)k[m].ease, u);
        }
        out->v[ch] = out->v[ch] * (1 - w) + v * w;
        i = j;
    }
}

/* ------------------------------------------------------------------ library */

/* short names for the channels */
#define PELV_X CH_R(J_PELVIS, 0)
#define PELV_Y CH_R(J_PELVIS, 1)
#define PELV_Z CH_R(J_PELVIS, 2)
#define CHEST_X CH_R(J_CHEST, 0)
#define CHEST_Y CH_R(J_CHEST, 1)
#define CHEST_Z CH_R(J_CHEST, 2)
#define NECK_X CH_R(J_NECK, 0)
#define NECK_Y CH_R(J_NECK, 1)
#define HEAD_X CH_R(J_HEAD, 0)
#define HEAD_Y CH_R(J_HEAD, 1)
#define HEAD_Z CH_R(J_HEAD, 2)
#define JAW_X  CH_R(J_JAW, 0)
#define UAL_X CH_R(J_UAL, 0)
#define UAL_Y CH_R(J_UAL, 1)
#define UAL_Z CH_R(J_UAL, 2)
#define UAR_X CH_R(J_UAR, 0)
#define UAR_Y CH_R(J_UAR, 1)
#define UAR_Z CH_R(J_UAR, 2)
#define FAL_X CH_R(J_FAL, 0)
#define FAL_Z CH_R(J_FAL, 2)
#define FAR_X CH_R(J_FAR, 0)
#define FAR_Z CH_R(J_FAR, 2)
#define EARL_Z CH_R(J_EAR_L, 2)
#define EARR_Z CH_R(J_EAR_R, 2)
#define TAIL_Z CH_R(J_TAIL, 2)

#define K(ch, t, v, e) { (uint8_t)(ch), (uint8_t)(e), (float)(t), (float)(v) }
#define S E_SMOOTH
#define L E_LIN
#define H E_HOLD
#define N E_SNAP
#define P E_SPRING
#define A E_ANTIC
#define CLIP(sym, nm, d, lp) static const ch_clip_t sym = { nm, (float)(d), lp, sym##_keys, (uint16_t)(sizeof(sym##_keys) / sizeof(sym##_keys[0])) }

/* ---- base loops: the motion under each state (faces mostly come from the emotion presets) ---- */

static const ch_key_t base_idle_keys[] = {
    K(PELV_Z, 0, 0, S), K(PELV_Z, 3, 0.02f, S), K(PELV_Z, 6, 0, S),
    K(HEAD_Z, 0, 0, S), K(HEAD_Z, 2.5f, 0.05f, S), K(HEAD_Z, 5, 0, S),
    K(UAL_Z, 0, 0.08f, S), K(UAR_Z, 0, -0.08f, S),
};
CLIP(base_idle, "idle", 6, 1);

static const ch_key_t base_listen_keys[] = {
    K(CHEST_X, 0, 0.10f, S),
    K(HEAD_Z, 0, 0.22f, S),
    K(HEAD_X, 0, 0.05f, S), K(HEAD_X, 2.4f, 0.05f, S), K(HEAD_X, 2.6f, 0.14f, N), K(HEAD_X, 2.8f, 0.05f, P),
    K(UAL_Z, 0, 0.10f, S), K(UAR_Z, 0, -0.10f, S),
    K(FAL_X, 0, -0.5f, S), K(FAR_X, 0, -0.5f, S),
    K(CH_GAZE_X, 0, 0, S), K(CH_GAZE_Y, 0, 0.1f, S),
    K(EARL_Z, 0, 0.3f, S), K(EARR_Z, 0, -0.3f, S),
};
CLIP(base_listen, "listen", 2.8f, 1);

static const ch_key_t base_think_keys[] = {
    K(CHEST_X, 0, -0.03f, S),
    K(NECK_Y, 0, 0.12f, S),
    K(HEAD_X, 0, -0.14f, S),
    K(HEAD_Y, 0, 0.25f, S),
    K(HEAD_Z, 0, 0.16f, S), K(HEAD_Z, 1.5f, 0.21f, S), K(HEAD_Z, 3, 0.16f, S),
    K(UAL_Z, 0, 0.08f, S), K(UAR_Z, 0, -0.15f, S), K(FAR_X, 0, -0.6f, S),
    K(CH_LID_L, 0, 0.45f, S), K(CH_LID_R, 0, 0.45f, S),
    K(CH_GAZE_X, 0, 0.5f, S), K(CH_GAZE_Y, 0, 0.8f, S),
};
CLIP(base_think, "think", 3, 1);

static const ch_key_t base_talk_keys[] = {
    K(HEAD_Z, 0, 0, S), K(HEAD_Z, 1.15f, 0.06f, S), K(HEAD_Z, 2.3f, 0, S),
    K(UAR_Z, 0, -0.35f, S), K(UAR_Z, 0.85f, -0.5f, S), K(UAR_Z, 1.7f, -0.35f, S),
    K(FAR_X, 0, -0.9f, S), K(FAR_X, 0.55f, -0.6f, S), K(FAR_X, 1.1f, -0.9f, S),
    K(UAL_Z, 0, 0.10f, S),
};
CLIP(base_talk, "talk", 2.3f, 1);

static const ch_key_t base_talk_happy_keys[] = {
    K(CH_TY, 0, 0, S), K(CH_TY, 0.3f, 0.02f, N), K(CH_TY, 0.6f, 0, S),
    K(HEAD_Z, 0, -0.08f, S), K(HEAD_Z, 0.9f, 0.08f, S), K(HEAD_Z, 1.8f, -0.08f, S),
    K(UAL_Z, 0, 0.5f, S), K(UAL_Z, 0.6f, 0.7f, S), K(UAL_Z, 1.2f, 0.5f, S),
    K(UAR_Z, 0, -0.5f, S), K(UAR_Z, 0.6f, -0.7f, S), K(UAR_Z, 1.2f, -0.5f, S),
    K(FAL_X, 0, -0.6f, S), K(FAR_X, 0, -0.6f, S),
};
CLIP(base_talk_happy, "talk-happy", 1.8f, 1);

static const ch_key_t base_talk_excited_keys[] = {
    K(CH_TY, 0, 0, N), K(CH_TY, 0.3f, 0.07f, N), K(CH_TY, 0.6f, 0, S),
    K(CH_SY, 0, 1, S), K(CH_SY, 0.2f, 0.95f, S), K(CH_SY, 0.35f, 1.06f, S), K(CH_SY, 0.6f, 1, S),
    K(UAL_Z, 0, 2.2f, S), K(UAL_Z, 0.3f, 2.5f, S), K(UAL_Z, 0.6f, 2.2f, S),
    K(UAR_Z, 0, -2.2f, S), K(UAR_Z, 0.3f, -2.5f, S), K(UAR_Z, 0.6f, -2.2f, S),
    K(HEAD_Z, 0, 0.1f, S), K(HEAD_Z, 0.6f, -0.1f, S), K(HEAD_Z, 1.2f, 0.1f, S),
    K(HEAD_X, 0, -0.1f, S),
};
CLIP(base_talk_excited, "talk-excited", 1.2f, 1);

static const ch_key_t base_talk_angry_keys[] = {
    K(CHEST_X, 0, 0.14f, S),
    K(HEAD_X, 0, 0.06f, S),
    K(HEAD_Y, 0, 0, S), K(HEAD_Y, 0.4f, -0.12f, N), K(HEAD_Y, 0.7f, 0.12f, N), K(HEAD_Y, 1.0f, 0, P), K(HEAD_Y, 2.4f, 0, S),
    K(UAL_Z, 0, 1.0f, S), K(UAL_Z, 0.5f, 1.25f, N), K(UAL_Z, 1.0f, 1.0f, P), K(UAL_Z, 2.4f, 1.0f, S),
    K(UAR_Z, 0, -1.0f, S), K(UAR_Z, 0.5f, -1.25f, N), K(UAR_Z, 1.0f, -1.0f, P), K(UAR_Z, 2.4f, -1.0f, S),
    K(FAL_X, 0, -0.3f, S), K(FAR_X, 0, -0.3f, S),
    K(CH_TY, 0, 0, H), K(CH_TY, 1.6f, 0.04f, N), K(CH_TY, 1.75f, 0, N), K(CH_TY, 2.4f, 0, H),
    K(CH_SY, 0, 1, S), K(CH_SY, 1.75f, 0.96f, N), K(CH_SY, 1.95f, 1, P),
};
CLIP(base_talk_angry, "talk-angry", 2.4f, 1);

static const ch_key_t base_talk_scared_keys[] = {
    K(CH_SY, 0, 0.94f, S), K(CH_SX, 0, 0.97f, S), K(CH_SZ, 0, 0.97f, S),
    K(CHEST_X, 0, 0.12f, S),
    K(HEAD_Y, 0, -0.3f, S), K(HEAD_Y, 0.45f, 0.3f, N), K(HEAD_Y, 1.1f, -0.3f, N), K(HEAD_Y, 1.4f, -0.3f, S),
    K(UAL_Z, 0, 0.5f, S), K(UAR_Z, 0, -0.5f, S),
    K(FAL_X, 0, -1.7f, S), K(FAR_X, 0, -1.7f, S),
    K(EARL_Z, 0, -0.4f, S), K(EARR_Z, 0, 0.4f, S),
};
CLIP(base_talk_scared, "talk-scared", 1.4f, 1);

static const ch_key_t base_talk_sad_keys[] = {
    K(CHEST_X, 0, 0.1f, S),
    K(HEAD_X, 0, 0.22f, S), K(HEAD_X, 1.5f, 0.27f, S), K(HEAD_X, 3, 0.22f, S),
    K(HEAD_Z, 0, 0.08f, S),
    K(UAL_Z, 0, 0.02f, S), K(UAR_Z, 0, -0.02f, S),
    K(EARL_Z, 0, -0.6f, S), K(EARR_Z, 0, 0.6f, S),
};
CLIP(base_talk_sad, "talk-sad", 3, 1);

static const ch_key_t base_talk_shy_keys[] = {
    K(HEAD_Y, 0, 0.4f, S), K(HEAD_X, 0, 0.12f, S),
    K(UAR_Z, 0, -2.0f, S), K(FAR_X, 0, -1.6f, S),
    K(FAR_Z, 0, 0, S), K(FAR_Z, 0.6f, 0.15f, S), K(FAR_Z, 1.2f, 0, S),
    K(CH_GAZE_X, 0, -0.8f, S),
};
CLIP(base_talk_shy, "talk-shy", 1.2f, 1);

static const ch_key_t base_talk_smug_keys[] = {
    K(CHEST_X, 0, -0.08f, S),
    K(HEAD_X, 0, -0.15f, S),
    K(HEAD_Y, 0, 0.15f, S), K(HEAD_Y, 2, -0.15f, S), K(HEAD_Y, 4, 0.15f, S),
    K(UAL_Z, 0, 0.9f, S), K(UAR_Z, 0, -0.9f, S), K(FAL_X, 0, -1.3f, S), K(FAR_X, 0, -1.3f, S),   /* arms folded */
};
CLIP(base_talk_smug, "talk-smug", 4, 1);

static const ch_key_t base_talk_sleepy_keys[] = {
    K(HEAD_X, 0, 0.1f, S), K(HEAD_X, 2, 0.22f, S), K(HEAD_X, 2.3f, 0.05f, N), K(HEAD_X, 4, 0.1f, S),
    K(HEAD_Z, 0, 0.1f, S),
    K(CHEST_X, 0, 0.06f, S),
};
CLIP(base_talk_sleepy, "talk-sleepy", 4, 1);

static const ch_key_t base_sleep_keys[] = {
    K(CHEST_X, 0, 0.12f, S),
    K(HEAD_X, 0, 0.30f, S), K(HEAD_X, 2.5f, 0.36f, S), K(HEAD_X, 5, 0.30f, S),
    K(HEAD_Z, 0, 0.12f, S),
    K(UAL_Z, 0, -0.02f, S), K(UAR_Z, 0, 0.02f, S),
    K(CH_LID_L, 0, 1, S), K(CH_LID_R, 0, 1, S),
    K(CH_BUBBLE, 0, 0.3f, S), K(CH_BUBBLE, 2.5f, 1, S), K(CH_BUBBLE, 5, 0.3f, S),
    K(CH_MOUTH, 0, 0, S), K(CH_MOUTH, 2.2f, 0, S), K(CH_MOUTH, 2.6f, 0.3f, S), K(CH_MOUTH, 3.2f, 0, S),
    K(CH_MOUTH_KIND, 0, VIS_O, H),
    K(CH_OVERLAY, 0, OV_ZZZ, H),
    K(EARL_Z, 0, -0.5f, S), K(EARR_Z, 0, 0.5f, S),
};
CLIP(base_sleep, "sleep", 5, 1);

static const ch_key_t base_happy_keys[] = {
    K(CH_TY, 0, 0, N), K(CH_TY, 0.45f, 0.06f, N), K(CH_TY, 0.9f, 0, S),
    K(CH_SY, 0, 0.96f, S), K(CH_SY, 0.2f, 1.05f, S), K(CH_SY, 0.9f, 0.96f, S),
    K(HEAD_Z, 0, 0.15f, S), K(HEAD_Z, 0.9f, -0.15f, S), K(HEAD_Z, 1.8f, 0.15f, S),
    K(PELV_Z, 0, -0.05f, S), K(PELV_Z, 0.9f, 0.05f, S), K(PELV_Z, 1.8f, -0.05f, S),
    K(UAL_Z, 0, 2.0f, S), K(UAL_Z, 0.3f, 2.4f, S), K(UAL_Z, 0.6f, 2.0f, S),
    K(UAR_Z, 0, -2.4f, S), K(UAR_Z, 0.3f, -2.0f, S), K(UAR_Z, 0.6f, -2.4f, S),
    K(FAL_Z, 0, 0.4f, S), K(FAR_Z, 0, -0.4f, S),
    K(CH_LID_L, 0, 0.75f, S), K(CH_LID_R, 0, 0.75f, S), K(CH_SMILE, 0, 1, S), K(CH_MOUTH, 0, 0.4f, S),
};
CLIP(base_happy, "happy", 1.8f, 1);

/* ---- one-shot scenes ---- */

static const ch_key_t act_yawn_keys[] = {
    K(HEAD_X, 0, 0, S), K(HEAD_X, 0.3f, 0.08f, S), K(HEAD_X, 0.9f, -0.28f, P), K(HEAD_X, 1.9f, -0.28f, S), K(HEAD_X, 2.6f, 0.04f, S), K(HEAD_X, 2.8f, 0, S),
    K(CHEST_X, 0, 0, S), K(CHEST_X, 0.9f, -0.08f, S), K(CHEST_X, 1.9f, -0.08f, S), K(CHEST_X, 2.6f, 0, S),
    K(CH_LID_L, 0, 0.3f, S), K(CH_LID_L, 0.8f, 1, S), K(CH_LID_L, 2.0f, 1, S), K(CH_LID_L, 2.6f, 0.5f, S),
    K(CH_LID_R, 0, 0.3f, S), K(CH_LID_R, 0.8f, 1, S), K(CH_LID_R, 2.0f, 1, S), K(CH_LID_R, 2.6f, 0.5f, S),
    K(CH_MOUTH, 0, 0, S), K(CH_MOUTH, 0.9f, 1, S), K(CH_MOUTH, 1.9f, 1, S), K(CH_MOUTH, 2.5f, 0, S),
    K(CH_MOUTH_KIND, 0, VIS_O, H), K(CH_MOUTH_KIND, 2.5f, VIS_REST, H),
    K(JAW_X, 0, 0, S), K(JAW_X, 0.9f, 0.35f, S), K(JAW_X, 1.9f, 0.35f, S), K(JAW_X, 2.5f, 0, S),
    K(UAL_Z, 0, 0.08f, S), K(UAL_Z, 1.1f, 2.3f, A), K(UAL_Z, 1.9f, 2.4f, S), K(UAL_Z, 2.7f, 0.08f, S),
    K(UAR_Z, 0, -0.08f, S), K(UAR_Z, 1.1f, -2.3f, A), K(UAR_Z, 1.9f, -2.4f, S), K(UAR_Z, 2.7f, -0.08f, S),
    K(CH_BROW_UP, 0, 0, S), K(CH_BROW_UP, 0.9f, 0.6f, S), K(CH_BROW_UP, 2.6f, 0, S),
    K(CH_TREMBLE, 0, 0, S), K(CH_TREMBLE, 2.2f, 0, S), K(CH_TREMBLE, 2.35f, 0.6f, S), K(CH_TREMBLE, 2.8f, 0, S),
    K(CH_TEAR, 0, 0, S), K(CH_TEAR, 1.5f, 0.3f, S), K(CH_TEAR, 2.8f, 0, S),
};
CLIP(act_yawn, "yawn", 2.8f, 0);

static const ch_key_t act_startle_keys[] = {
    K(CH_TY, 0, 0, N), K(CH_TY, 0.15f, 0.12f, N), K(CH_TY, 0.45f, 0, P),
    K(CH_SY, 0, 1, N), K(CH_SY, 0.12f, 1.15f, N), K(CH_SY, 0.5f, 0.92f, S), K(CH_SY, 0.85f, 1, P),
    K(CH_WIDE, 0, 1, N), K(CH_WIDE, 0.7f, 1, S), K(CH_WIDE, 1.0f, 0, S),
    K(CH_LID_L, 0, 0, N), K(CH_LID_R, 0, 0, N),
    K(CH_MOUTH, 0, 0.6f, N), K(CH_MOUTH, 0.5f, 0.6f, S), K(CH_MOUTH, 0.8f, 0, S),
    K(CH_MOUTH_KIND, 0, VIS_O, H), K(CH_MOUTH_KIND, 0.8f, VIS_REST, H),
    K(CH_BROW_UP, 0, 1, N), K(CH_BROW_UP, 0.9f, 0, S),
    K(UAL_Z, 0, 0.1f, N), K(UAL_Z, 0.15f, 1.3f, N), K(UAL_Z, 0.9f, 0.1f, S),
    K(UAR_Z, 0, -0.1f, N), K(UAR_Z, 0.15f, -1.3f, N), K(UAR_Z, 0.9f, -0.1f, S),
    K(HEAD_X, 0, 0, N), K(HEAD_X, 0.15f, -0.15f, N), K(HEAD_X, 0.6f, 0, P),
    K(EARL_Z, 0, 0, N), K(EARL_Z, 0.12f, 0.6f, N), K(EARL_Z, 0.9f, 0.2f, S),
    K(EARR_Z, 0, 0, N), K(EARR_Z, 0.12f, -0.6f, N), K(EARR_Z, 0.9f, -0.2f, S),
    K(CH_OVERLAY, 0, OV_EXCLAIM, H), K(CH_OVERLAY, 0.8f, OV_NONE, H),
};
CLIP(act_startle, "startle", 1.0f, 0);

static const ch_key_t act_wake_keys[] = {
    K(CH_TY, 0, 0, N), K(CH_TY, 0.15f, 0.05f, N), K(CH_TY, 0.4f, 0, P),
    K(HEAD_X, 0, 0.3f, N), K(HEAD_X, 0.2f, -0.12f, N), K(HEAD_X, 0.6f, 0.05f, P), K(HEAD_X, 2.5f, 0, S),
    K(HEAD_Y, 0, 0, S), K(HEAD_Y, 0.8f, -0.45f, S), K(HEAD_Y, 1.4f, 0.45f, S), K(HEAD_Y, 2.2f, 0, S),
    K(CH_LID_L, 0, 1, N), K(CH_LID_L, 0.2f, 0.2f, N), K(CH_LID_L, 0.9f, 0.7f, S), K(CH_LID_L, 1.9f, 0.7f, S), K(CH_LID_L, 2.4f, 0.3f, S),
    K(CH_LID_R, 0, 1, N), K(CH_LID_R, 0.2f, 0.2f, N), K(CH_LID_R, 0.9f, 0.7f, S), K(CH_LID_R, 1.9f, 0.7f, S), K(CH_LID_R, 2.4f, 0.3f, S),
    K(CH_WIDE, 0, 0, N), K(CH_WIDE, 0.2f, 0.7f, N), K(CH_WIDE, 0.8f, 0, S),
    K(CH_MOUTH, 0, 0, N), K(CH_MOUTH, 0.2f, 0.5f, N), K(CH_MOUTH, 0.7f, 0, S),
    K(CH_MOUTH_KIND, 0, VIS_O, H), K(CH_MOUTH_KIND, 0.7f, VIS_REST, H),
    K(UAR_Z, 0, 0, S), K(UAR_Z, 1.0f, -1.6f, S), K(UAR_Z, 1.9f, -1.6f, S), K(UAR_Z, 2.5f, 0, S),
    K(FAR_X, 0, 0, S), K(FAR_X, 1.0f, -2.0f, S), K(FAR_X, 1.3f, -1.8f, S), K(FAR_X, 1.6f, -2.0f, S), K(FAR_X, 1.9f, -1.8f, S), K(FAR_X, 2.5f, 0, S),
    K(CH_BUBBLE, 0, 1, N), K(CH_BUBBLE, 0.15f, 0, N),
    K(CH_OVERLAY, 0, OV_NONE, H),
};
CLIP(act_wake, "wake", 2.5f, 0);

static const ch_key_t act_nod_keys[] = {
    K(HEAD_X, 0, 0, N), K(HEAD_X, 0.18f, 0.16f, N), K(HEAD_X, 0.5f, 0, P),
};
CLIP(act_nod, "nod", 0.5f, 0);

static const ch_key_t act_doze_keys[] = {
    K(CH_LID_L, 0, 0.3f, S), K(CH_LID_L, 2.0f, 0.65f, S), K(CH_LID_L, 3.5f, 1, S), K(CH_LID_L, 5.3f, 1, N), K(CH_LID_L, 5.45f, 0, N), K(CH_LID_L, 6, 0.3f, S),
    K(CH_LID_R, 0, 0.3f, S), K(CH_LID_R, 2.0f, 0.65f, S), K(CH_LID_R, 3.5f, 1, S), K(CH_LID_R, 5.3f, 1, N), K(CH_LID_R, 5.45f, 0, N), K(CH_LID_R, 6, 0.3f, S),
    K(HEAD_X, 0, 0, S), K(HEAD_X, 1.5f, 0.08f, S), K(HEAD_X, 3.5f, 0.26f, S), K(HEAD_X, 5.3f, 0.3f, S), K(HEAD_X, 5.5f, -0.12f, N), K(HEAD_X, 6, 0, P),
    K(CHEST_X, 0, 0, S), K(CHEST_X, 3.5f, 0.08f, S), K(CHEST_X, 5.5f, -0.02f, N), K(CHEST_X, 6, 0, S),
    K(CH_BUBBLE, 0, 0, S), K(CH_BUBBLE, 3.0f, 0.2f, S), K(CH_BUBBLE, 5.2f, 0.9f, S), K(CH_BUBBLE, 5.35f, 0, N),
    K(CH_WIDE, 0, 0, N), K(CH_WIDE, 5.3f, 0, N), K(CH_WIDE, 5.5f, 0.7f, N), K(CH_WIDE, 6, 0, S),
    K(CH_MOUTH, 0, 0, S), K(CH_MOUTH, 5.3f, 0, N), K(CH_MOUTH, 5.5f, 0.35f, N), K(CH_MOUTH, 6, 0, S),
    K(CH_MOUTH_KIND, 0, VIS_REST, H), K(CH_MOUTH_KIND, 5.4f, VIS_O, H), K(CH_MOUTH_KIND, 6, VIS_REST, H),
    K(CH_OVERLAY, 0, OV_NONE, H), K(CH_OVERLAY, 2.6f, OV_ZZZ, H), K(CH_OVERLAY, 5.3f, OV_NONE, H),
    K(EARL_Z, 0, 0, S), K(EARL_Z, 3.5f, -0.5f, S), K(EARL_Z, 5.5f, 0.3f, N), K(EARL_Z, 6, 0, P),
    K(EARR_Z, 0, 0, S), K(EARR_Z, 3.5f, 0.5f, S), K(EARR_Z, 5.5f, -0.3f, N), K(EARR_Z, 6, 0, P),
};
CLIP(act_doze, "doze", 6, 0);

static const ch_key_t act_scratch_head_keys[] = {
    K(UAR_Z, 0, -0.1f, S), K(UAR_Z, 0.55f, -2.3f, A), K(UAR_Z, 1.9f, -2.3f, S), K(UAR_Z, 2.4f, -0.1f, S),
    K(FAR_X, 0, 0, S), K(FAR_X, 0.55f, -1.7f, S), K(FAR_X, 1.9f, -1.7f, S), K(FAR_X, 2.4f, 0, S),
    K(FAR_Z, 0, 0, S), K(FAR_Z, 0.7f, 0.12f, L), K(FAR_Z, 0.9f, -0.12f, L), K(FAR_Z, 1.1f, 0.12f, L), K(FAR_Z, 1.3f, -0.12f, L), K(FAR_Z, 1.5f, 0.12f, L), K(FAR_Z, 1.7f, -0.12f, L), K(FAR_Z, 2.0f, 0, S),
    K(HEAD_Z, 0, 0, S), K(HEAD_Z, 0.7f, -0.22f, S), K(HEAD_Z, 1.9f, -0.22f, S), K(HEAD_Z, 2.4f, 0, S),
    K(HEAD_Y, 0, 0, S), K(HEAD_Y, 0.7f, -0.15f, S), K(HEAD_Y, 1.9f, -0.15f, S), K(HEAD_Y, 2.4f, 0, S),
    K(CH_BROW_L, 0, 0, S), K(CH_BROW_L, 0.6f, -0.5f, S), K(CH_BROW_L, 2.0f, -0.5f, S), K(CH_BROW_L, 2.4f, 0, S),
    K(CH_BROW_R, 0, 0, S), K(CH_BROW_R, 0.6f, 0.35f, S), K(CH_BROW_R, 2.0f, 0.35f, S), K(CH_BROW_R, 2.4f, 0, S),
    K(CH_GAZE_X, 0, 0, S), K(CH_GAZE_X, 0.6f, -0.6f, S), K(CH_GAZE_X, 2.1f, -0.6f, S), K(CH_GAZE_X, 2.4f, 0, S),
    K(CH_GAZE_Y, 0, 0, S), K(CH_GAZE_Y, 0.6f, 0.7f, S), K(CH_GAZE_Y, 2.1f, 0.7f, S), K(CH_GAZE_Y, 2.4f, 0, S),
    K(CH_MOUTH, 0, 0, S), K(CH_MOUTH, 0.8f, 0.2f, S), K(CH_MOUTH, 2.0f, 0.2f, S), K(CH_MOUTH, 2.4f, 0, S),
    K(CH_OVERLAY, 0, OV_NONE, H), K(CH_OVERLAY, 0.7f, OV_QUESTION, H), K(CH_OVERLAY, 2.1f, OV_NONE, H),
};
CLIP(act_scratch_head, "scratch-head", 2.4f, 0);

static const ch_key_t act_belly_rub_keys[] = {
    K(UAR_Z, 0, -0.1f, S), K(UAR_Z, 0.5f, -0.5f, S), K(UAR_Z, 2.6f, -0.5f, S), K(UAR_Z, 3.0f, -0.1f, S),
    K(FAR_X, 0, 0, S), K(FAR_X, 0.5f, -1.15f, S), K(FAR_X, 2.6f, -1.15f, S), K(FAR_X, 3.0f, 0, S),
    K(FAR_Z, 0, 0, S), K(FAR_Z, 0.75f, 0.2f, S), K(FAR_Z, 1.25f, -0.2f, S), K(FAR_Z, 1.75f, 0.2f, S), K(FAR_Z, 2.25f, -0.2f, S), K(FAR_Z, 2.7f, 0, S),
    K(CH_MOUTH_KIND, 0, VIS_REST, H), K(CH_MOUTH_KIND, 0.4f, VIS_LICK, H), K(CH_MOUTH_KIND, 2.6f, VIS_REST, H),
    K(CH_MOUTH, 0, 0, S), K(CH_MOUTH, 0.5f, 0.35f, S), K(CH_MOUTH, 2.5f, 0.35f, S), K(CH_MOUTH, 3.0f, 0, S),
    K(CH_DROOL, 0, 0, S), K(CH_DROOL, 1.2f, 0.8f, S), K(CH_DROOL, 2.6f, 0.8f, S), K(CH_DROOL, 3.0f, 0, S),
    K(CH_SMILE, 0, 0, S), K(CH_SMILE, 0.5f, 0.8f, S), K(CH_SMILE, 3.0f, 0.3f, S),
    K(CH_LID_L, 0, 0.3f, S), K(CH_LID_L, 0.6f, 0.55f, S), K(CH_LID_L, 2.6f, 0.55f, S), K(CH_LID_L, 3.0f, 0.3f, S),
    K(CH_LID_R, 0, 0.3f, S), K(CH_LID_R, 0.6f, 0.55f, S), K(CH_LID_R, 2.6f, 0.55f, S), K(CH_LID_R, 3.0f, 0.3f, S),
    K(HEAD_Z, 0, 0, S), K(HEAD_Z, 0.6f, 0.15f, S), K(HEAD_Z, 2.6f, 0.15f, S), K(HEAD_Z, 3.0f, 0, S),
    K(CH_GAZE_Y, 0, 0, S), K(CH_GAZE_Y, 0.6f, 0.6f, S), K(CH_GAZE_Y, 2.6f, 0.6f, S), K(CH_GAZE_Y, 3.0f, 0, S),
    K(CH_OVERLAY, 0, OV_NONE, H), K(CH_OVERLAY, 1.0f, OV_HEART, H), K(CH_OVERLAY, 2.6f, OV_NONE, H),
};
CLIP(act_belly_rub, "belly-rub", 3.0f, 0);

static const ch_key_t act_wave_keys[] = {
    K(UAL_Z, 0, 0.1f, S), K(UAL_Z, 0.35f, 2.1f, A), K(UAL_Z, 1.4f, 2.1f, S), K(UAL_Z, 1.8f, 0.1f, S),
    K(FAL_Z, 0, 0, S), K(FAL_Z, 0.5f, 0.5f, S), K(FAL_Z, 0.75f, -0.5f, S), K(FAL_Z, 1.0f, 0.5f, S), K(FAL_Z, 1.25f, -0.5f, S), K(FAL_Z, 1.5f, 0, S),
    K(HEAD_Z, 0, 0, S), K(HEAD_Z, 0.5f, -0.12f, S), K(HEAD_Z, 1.5f, -0.12f, S), K(HEAD_Z, 1.8f, 0, S),
    K(CH_SMILE, 0, 0.2f, S), K(CH_SMILE, 0.4f, 0.9f, S), K(CH_SMILE, 1.8f, 0.3f, S),
    K(CH_BROW_UP, 0, 0, S), K(CH_BROW_UP, 0.4f, 0.4f, S), K(CH_BROW_UP, 1.8f, 0, S),
    K(CH_LID_L, 0, 0.3f, S), K(CH_LID_L, 0.4f, 0.1f, S), K(CH_LID_L, 1.8f, 0.3f, S),
    K(CH_LID_R, 0, 0.3f, S), K(CH_LID_R, 0.4f, 0.1f, S), K(CH_LID_R, 1.8f, 0.3f, S),
    K(EARL_Z, 0, 0, S), K(EARL_Z, 0.4f, 0.4f, P), K(EARL_Z, 1.8f, 0, S),
    K(EARR_Z, 0, 0, S), K(EARR_Z, 0.4f, -0.4f, P), K(EARR_Z, 1.8f, 0, S),
};
CLIP(act_wave, "wave", 1.8f, 0);

static const ch_key_t act_hide_keys[] = {
    K(UAL_Z, 0, 0.1f, N), K(UAL_Z, 0.3f, 1.9f, N), K(UAL_Z, 2.6f, 1.9f, S), K(UAL_Z, 3.0f, 0.1f, S),
    K(UAR_Z, 0, -0.1f, N), K(UAR_Z, 0.3f, -1.9f, N), K(UAR_Z, 2.6f, -1.9f, S), K(UAR_Z, 3.0f, -0.1f, S),
    K(FAL_X, 0, 0, N), K(FAL_X, 0.3f, -1.9f, N), K(FAL_X, 2.6f, -1.9f, S), K(FAL_X, 3.0f, 0, S),
    K(FAR_X, 0, 0, N), K(FAR_X, 0.3f, -1.9f, N), K(FAR_X, 2.6f, -1.9f, S), K(FAR_X, 3.0f, 0, S),
    K(CH_SY, 0, 1, N), K(CH_SY, 0.3f, 0.9f, N), K(CH_SY, 2.6f, 0.9f, S), K(CH_SY, 3.0f, 1, P),
    K(CHEST_X, 0, 0, N), K(CHEST_X, 0.3f, 0.18f, N), K(CHEST_X, 2.6f, 0.18f, S), K(CHEST_X, 3.0f, 0, S),
    K(CH_TREMBLE, 0, 0, N), K(CH_TREMBLE, 0.3f, 0.8f, N), K(CH_TREMBLE, 2.6f, 0.8f, S), K(CH_TREMBLE, 3.0f, 0, S),
    K(CH_WIDE, 0, 1, N), K(CH_WIDE, 2.8f, 1, S), K(CH_WIDE, 3.0f, 0.3f, S),
    K(CH_SWEAT, 0, 0, N), K(CH_SWEAT, 0.5f, 1, S), K(CH_SWEAT, 3.0f, 0.3f, S),
    K(CH_BROW_L, 0, 0, N), K(CH_BROW_L, 0.3f, -0.7f, N), K(CH_BROW_L, 3.0f, -0.2f, S),
    K(CH_BROW_R, 0, 0, N), K(CH_BROW_R, 0.3f, -0.7f, N), K(CH_BROW_R, 3.0f, -0.2f, S),
    K(HEAD_Z, 0, 0, S), K(HEAD_Z, 1.4f, 0, S), K(HEAD_Z, 1.7f, 0.28f, S), K(HEAD_Z, 2.3f, 0.28f, S), K(HEAD_Z, 2.6f, 0, S),   /* peeks */
    K(CH_MOUTH, 0, 0.3f, N), K(CH_MOUTH, 3.0f, 0, S),
    K(CH_MOUTH_KIND, 0, VIS_O, H), K(CH_MOUTH_KIND, 2.8f, VIS_REST, H),
    K(CH_OVERLAY, 0, OV_SWEAT, H), K(CH_OVERLAY, 2.8f, OV_NONE, H),
};
CLIP(act_hide, "hide", 3.0f, 0);

static const ch_key_t act_laugh_keys[] = {
    K(HEAD_X, 0, 0, S), K(HEAD_X, 0.3f, -0.28f, P), K(HEAD_X, 2.0f, -0.25f, S), K(HEAD_X, 2.6f, 0, S),
    K(CHEST_X, 0, 0, S), K(CHEST_X, 0.3f, -0.12f, S), K(CHEST_X, 2.0f, -0.12f, S), K(CHEST_X, 2.6f, 0, S),
    K(CH_MOUTH, 0, 0, S), K(CH_MOUTH, 0.3f, 1, S), K(CH_MOUTH, 0.48f, 0.5f, L), K(CH_MOUTH, 0.66f, 1, L), K(CH_MOUTH, 0.84f, 0.5f, L), K(CH_MOUTH, 1.02f, 1, L), K(CH_MOUTH, 1.2f, 0.5f, L), K(CH_MOUTH, 1.38f, 1, L), K(CH_MOUTH, 1.56f, 0.5f, L), K(CH_MOUTH, 1.74f, 1, L), K(CH_MOUTH, 1.92f, 0.5f, L), K(CH_MOUTH, 2.1f, 0.8f, L), K(CH_MOUTH, 2.6f, 0, S),
    K(CH_MOUTH_KIND, 0, VIS_LAUGH, H), K(CH_MOUTH_KIND, 2.4f, VIS_REST, H),
    K(CH_SMILE, 0, 1, S), K(CH_SMILE, 2.6f, 0.6f, S),
    K(CH_LID_L, 0, 0.8f, S), K(CH_LID_L, 2.3f, 0.8f, S), K(CH_LID_L, 2.6f, 0.3f, S),
    K(CH_LID_R, 0, 0.8f, S), K(CH_LID_R, 2.3f, 0.8f, S), K(CH_LID_R, 2.6f, 0.3f, S),
    K(CH_TY, 0, 0, S), K(CH_TY, 0.48f, 0.02f, L), K(CH_TY, 0.66f, 0, L), K(CH_TY, 0.84f, 0.02f, L), K(CH_TY, 1.02f, 0, L), K(CH_TY, 1.2f, 0.02f, L), K(CH_TY, 1.38f, 0, L), K(CH_TY, 1.56f, 0.02f, L), K(CH_TY, 1.74f, 0, L), K(CH_TY, 1.92f, 0.02f, L), K(CH_TY, 2.1f, 0, L),
    K(UAL_Z, 0, 0.1f, S), K(UAL_Z, 0.4f, 0.5f, S), K(UAL_Z, 2.2f, 0.5f, S), K(UAL_Z, 2.6f, 0.1f, S),
    K(UAR_Z, 0, -0.1f, S), K(UAR_Z, 0.4f, -0.5f, S), K(UAR_Z, 2.2f, -0.5f, S), K(UAR_Z, 2.6f, -0.1f, S),
    K(FAL_X, 0, 0, S), K(FAL_X, 0.4f, -1.1f, S), K(FAL_X, 2.2f, -1.1f, S), K(FAL_X, 2.6f, 0, S),
    K(FAR_X, 0, 0, S), K(FAR_X, 0.4f, -1.1f, S), K(FAR_X, 2.2f, -1.1f, S), K(FAR_X, 2.6f, 0, S),
    K(CH_TEAR, 0, 0, S), K(CH_TEAR, 1.4f, 0.6f, S), K(CH_TEAR, 2.6f, 0, S),
};
CLIP(act_laugh, "laugh", 2.6f, 0);

static const ch_key_t act_shy_keys[] = {
    K(CH_BLUSH, 0, 0, S), K(CH_BLUSH, 0.3f, 1, S), K(CH_BLUSH, 2.2f, 1, S), K(CH_BLUSH, 2.5f, 0.4f, S),
    K(HEAD_Y, 0, 0, S), K(HEAD_Y, 0.5f, 0.45f, S), K(HEAD_Y, 2.1f, 0.45f, S), K(HEAD_Y, 2.5f, 0, S),
    K(HEAD_X, 0, 0, S), K(HEAD_X, 0.5f, 0.12f, S), K(HEAD_X, 2.1f, 0.12f, S), K(HEAD_X, 2.5f, 0, S),
    K(CH_GAZE_X, 0, 0, S), K(CH_GAZE_X, 0.4f, -0.8f, S), K(CH_GAZE_X, 2.1f, -0.8f, S), K(CH_GAZE_X, 2.5f, 0, S),
    K(UAR_Z, 0, -0.1f, S), K(UAR_Z, 0.6f, -2.0f, S), K(UAR_Z, 2.1f, -2.0f, S), K(UAR_Z, 2.5f, -0.1f, S),
    K(FAR_X, 0, 0, S), K(FAR_X, 0.6f, -1.6f, S), K(FAR_X, 2.1f, -1.6f, S), K(FAR_X, 2.5f, 0, S),
    K(FAR_Z, 0, 0, S), K(FAR_Z, 0.9f, 0.15f, S), K(FAR_Z, 1.3f, -0.1f, S), K(FAR_Z, 1.7f, 0.15f, S), K(FAR_Z, 2.1f, 0, S),
    K(CH_SMILE, 0, 0.2f, S), K(CH_SMILE, 0.4f, 0.6f, S), K(CH_SMILE, 2.5f, 0.3f, S),
    K(CH_LID_L, 0, 0.3f, S), K(CH_LID_L, 0.5f, 0.5f, S), K(CH_LID_L, 2.5f, 0.3f, S),
    K(CH_LID_R, 0, 0.3f, S), K(CH_LID_R, 0.5f, 0.5f, S), K(CH_LID_R, 2.5f, 0.3f, S),
    K(CH_OVERLAY, 0, OV_NONE, H), K(CH_OVERLAY, 0.6f, OV_HEART, H), K(CH_OVERLAY, 2.0f, OV_NONE, H),
};
CLIP(act_shy, "shy", 2.5f, 0);

static const ch_key_t act_eat_keys[] = {
    K(UAR_Z, 0, -0.1f, S), K(UAR_Z, 0.5f, -0.9f, S), K(UAR_Z, 2.6f, -0.9f, S), K(UAR_Z, 3.0f, -0.1f, S),
    K(FAR_X, 0, 0, S), K(FAR_X, 0.5f, -1.7f, S), K(FAR_X, 0.8f, -1.5f, S), K(FAR_X, 1.1f, -1.7f, S), K(FAR_X, 1.5f, -1.5f, S), K(FAR_X, 1.8f, -1.7f, S), K(FAR_X, 2.6f, -1.6f, S), K(FAR_X, 3.0f, 0, S),
    K(CH_MOUTH, 0, 0, S), K(CH_MOUTH, 0.6f, 0.7f, S), K(CH_MOUTH, 0.8f, 0.1f, L), K(CH_MOUTH, 1.0f, 0.5f, L), K(CH_MOUTH, 1.2f, 0.1f, L), K(CH_MOUTH, 1.4f, 0.5f, L), K(CH_MOUTH, 1.6f, 0.1f, L), K(CH_MOUTH, 1.8f, 0.5f, L), K(CH_MOUTH, 2.0f, 0.1f, L), K(CH_MOUTH, 2.2f, 0.5f, L), K(CH_MOUTH, 2.4f, 0.1f, L), K(CH_MOUTH, 2.6f, 0.3f, L), K(CH_MOUTH, 3.0f, 0, S),
    K(CH_MOUTH_KIND, 0, VIS_A, H), K(CH_MOUTH_KIND, 0.8f, VIS_CHEW, H), K(CH_MOUTH_KIND, 2.7f, VIS_REST, H),
    K(CH_SMILE, 0, 0.2f, S), K(CH_SMILE, 0.8f, 0.7f, S), K(CH_SMILE, 3.0f, 0.3f, S),
    K(CH_LID_L, 0, 0.3f, S), K(CH_LID_L, 0.8f, 0.55f, S), K(CH_LID_L, 3.0f, 0.3f, S),
    K(CH_LID_R, 0, 0.3f, S), K(CH_LID_R, 0.8f, 0.55f, S), K(CH_LID_R, 3.0f, 0.3f, S),
    K(HEAD_Z, 0, 0, S), K(HEAD_Z, 1.0f, 0.1f, S), K(HEAD_Z, 1.7f, -0.1f, S), K(HEAD_Z, 2.4f, 0.1f, S), K(HEAD_Z, 3.0f, 0, S),
    K(CH_OVERLAY, 0, OV_NONE, H), K(CH_OVERLAY, 1.2f, OV_HEART, H), K(CH_OVERLAY, 2.6f, OV_NONE, H),
};
CLIP(act_eat, "eat", 3.0f, 0);

static const ch_key_t act_stomp_keys[] = {
    K(CH_TY, 0, 0, N), K(CH_TY, 0.15f, 0.06f, N), K(CH_TY, 0.3f, 0, N), K(CH_TY, 0.6f, 0, H), K(CH_TY, 0.75f, 0.06f, N), K(CH_TY, 0.9f, 0, N),
    K(CH_SY, 0, 1, N), K(CH_SY, 0.3f, 0.94f, N), K(CH_SY, 0.5f, 1, P), K(CH_SY, 0.9f, 0.94f, N), K(CH_SY, 1.1f, 1, P),
    K(CHEST_X, 0, 0, S), K(CHEST_X, 0.2f, 0.16f, N), K(CHEST_X, 1.3f, 0.16f, S), K(CHEST_X, 1.6f, 0, S),
    K(UAL_Z, 0, 0.1f, S), K(UAL_Z, 0.2f, 1.0f, N), K(UAL_Z, 1.3f, 1.0f, S), K(UAL_Z, 1.6f, 0.1f, S),
    K(UAR_Z, 0, -0.1f, S), K(UAR_Z, 0.2f, -1.0f, N), K(UAR_Z, 1.3f, -1.0f, S), K(UAR_Z, 1.6f, -0.1f, S),
    K(FAL_X, 0, 0, S), K(FAL_X, 0.2f, -0.4f, N), K(FAL_X, 1.6f, 0, S),
    K(FAR_X, 0, 0, S), K(FAR_X, 0.2f, -0.4f, N), K(FAR_X, 1.6f, 0, S),
    K(CH_BROW_L, 0, 0, N), K(CH_BROW_L, 0.15f, 0.9f, N), K(CH_BROW_L, 1.4f, 0.9f, S), K(CH_BROW_L, 1.6f, 0.3f, S),
    K(CH_BROW_R, 0, 0, N), K(CH_BROW_R, 0.15f, 0.9f, N), K(CH_BROW_R, 1.4f, 0.9f, S), K(CH_BROW_R, 1.6f, 0.3f, S),
    K(CH_MOUTH, 0, 0, N), K(CH_MOUTH, 0.15f, 0.7f, N), K(CH_MOUTH, 1.3f, 0.7f, S), K(CH_MOUTH, 1.6f, 0, S),
    K(CH_MOUTH_KIND, 0, VIS_TEETH, H), K(CH_MOUTH_KIND, 1.5f, VIS_REST, H),
    K(CH_SMILE, 0, 0, N), K(CH_SMILE, 0.15f, -0.6f, N), K(CH_SMILE, 1.6f, 0, S),
    K(HEAD_X, 0, 0, S), K(HEAD_X, 0.2f, 0.1f, N), K(HEAD_X, 1.6f, 0, S),
    K(CH_OVERLAY, 0, OV_ANGER, H), K(CH_OVERLAY, 1.4f, OV_NONE, H),
};
CLIP(act_stomp, "stomp", 1.6f, 0);

static const ch_key_t act_point_keys[] = {
    K(UAR_X, 0, 0, S), K(UAR_X, 0.4f, -1.5f, A), K(UAR_X, 1.2f, -1.5f, S), K(UAR_X, 1.5f, 0, S),
    K(UAR_Z, 0, -0.1f, S), K(UAR_Z, 0.4f, -0.3f, S), K(UAR_Z, 1.5f, -0.1f, S),
    K(FAR_X, 0, 0, S), K(FAR_X, 0.4f, -0.15f, S), K(FAR_X, 1.5f, 0, S),
    K(HEAD_X, 0, 0, S), K(HEAD_X, 0.4f, 0.06f, S), K(HEAD_X, 1.5f, 0, S),
    K(CH_GAZE_X, 0, 0, S), K(CH_GAZE_Y, 0, 0, S),
};
CLIP(act_point, "point", 1.5f, 0);

static const ch_key_t act_lick_keys[] = {
    K(CH_MOUTH_KIND, 0, VIS_LICK, H), K(CH_MOUTH_KIND, 1.05f, VIS_REST, H),
    K(CH_MOUTH, 0, 0, S), K(CH_MOUTH, 0.2f, 0.35f, S), K(CH_MOUTH, 0.9f, 0.35f, S), K(CH_MOUTH, 1.2f, 0, S),
    K(CH_DROOL, 0, 0, S), K(CH_DROOL, 0.6f, 0.6f, S), K(CH_DROOL, 1.2f, 0, S),
    K(CH_SMILE, 0, 0.2f, S), K(CH_SMILE, 0.3f, 0.6f, S), K(CH_SMILE, 1.2f, 0.3f, S),
    K(CH_LID_L, 0, 0.3f, S), K(CH_LID_L, 0.3f, 0.55f, S), K(CH_LID_L, 1.2f, 0.3f, S),
    K(CH_LID_R, 0, 0.3f, S), K(CH_LID_R, 0.3f, 0.55f, S), K(CH_LID_R, 1.2f, 0.3f, S),
};
CLIP(act_lick, "lick", 1.2f, 0);

static const ch_key_t act_shiver_keys[] = {
    K(CH_TREMBLE, 0, 0, N), K(CH_TREMBLE, 0.2f, 1, N), K(CH_TREMBLE, 2.1f, 1, S), K(CH_TREMBLE, 2.5f, 0, S),
    K(UAL_Z, 0, 0.1f, S), K(UAL_Z, 0.3f, 0.9f, N), K(UAL_Z, 2.2f, 0.9f, S), K(UAL_Z, 2.5f, 0.1f, S),
    K(UAR_Z, 0, -0.1f, S), K(UAR_Z, 0.3f, -0.9f, N), K(UAR_Z, 2.2f, -0.9f, S), K(UAR_Z, 2.5f, -0.1f, S),
    K(FAL_X, 0, 0, S), K(FAL_X, 0.3f, -1.5f, N), K(FAL_X, 2.2f, -1.5f, S), K(FAL_X, 2.5f, 0, S),
    K(FAR_X, 0, 0, S), K(FAR_X, 0.3f, -1.5f, N), K(FAR_X, 2.2f, -1.5f, S), K(FAR_X, 2.5f, 0, S),
    K(CH_SY, 0, 1, S), K(CH_SY, 0.3f, 0.94f, S), K(CH_SY, 2.2f, 0.94f, S), K(CH_SY, 2.5f, 1, P),
    K(HEAD_Y, 0, 0, S), K(HEAD_Y, 0.6f, -0.3f, N), K(HEAD_Y, 1.2f, 0.3f, N), K(HEAD_Y, 1.8f, 0, S),
    K(CH_WIDE, 0, 0.7f, N), K(CH_WIDE, 2.2f, 0.7f, S), K(CH_WIDE, 2.5f, 0, S),
    K(CH_SWEAT, 0, 0, S), K(CH_SWEAT, 0.5f, 0.8f, S), K(CH_SWEAT, 2.5f, 0, S),
    K(CH_BROW_L, 0, 0, S), K(CH_BROW_L, 0.3f, -0.5f, S), K(CH_BROW_L, 2.5f, 0, S),
    K(CH_BROW_R, 0, 0, S), K(CH_BROW_R, 0.3f, -0.5f, S), K(CH_BROW_R, 2.5f, 0, S),
    K(CH_MOUTH, 0, 0.2f, S), K(CH_MOUTH, 2.5f, 0, S),
    K(CH_MOUTH_KIND, 0, VIS_U, H), K(CH_MOUTH_KIND, 2.4f, VIS_REST, H),
};
CLIP(act_shiver, "shiver", 2.5f, 0);

static const ch_key_t act_look_around_keys[] = {
    K(HEAD_Y, 0, 0, S), K(HEAD_Y, 0.7f, -0.45f, S), K(HEAD_Y, 1.3f, -0.45f, S), K(HEAD_Y, 2.0f, 0.45f, S), K(HEAD_Y, 2.5f, 0.45f, S), K(HEAD_Y, 3.0f, 0, S),
    K(NECK_Y, 0, 0, S), K(NECK_Y, 0.7f, -0.2f, S), K(NECK_Y, 1.3f, -0.2f, S), K(NECK_Y, 2.0f, 0.2f, S), K(NECK_Y, 2.5f, 0.2f, S), K(NECK_Y, 3.0f, 0, S),
    K(CH_GAZE_X, 0, 0, S), K(CH_GAZE_X, 0.5f, -0.8f, S), K(CH_GAZE_X, 1.4f, -0.8f, S), K(CH_GAZE_X, 1.9f, 0.8f, S), K(CH_GAZE_X, 2.6f, 0.8f, S), K(CH_GAZE_X, 3.0f, 0, S),
    K(CHEST_X, 0, 0, S), K(CHEST_X, 2.3f, -0.05f, S), K(CHEST_X, 2.8f, 0.07f, S), K(CHEST_X, 3.2f, 0, S),      /* sigh */
    K(CH_LID_L, 0, 0.3f, S), K(CH_LID_L, 2.8f, 0.6f, S), K(CH_LID_L, 3.2f, 0.3f, S),
    K(CH_LID_R, 0, 0.3f, S), K(CH_LID_R, 2.8f, 0.6f, S), K(CH_LID_R, 3.2f, 0.3f, S),
};
CLIP(act_look_around, "look-around", 3.2f, 0);

static const ch_key_t act_hum_keys[] = {
    K(PELV_Z, 0, 0, S), K(PELV_Z, 0.5f, 0.04f, S), K(PELV_Z, 1.5f, -0.04f, S), K(PELV_Z, 2.5f, 0.04f, S), K(PELV_Z, 3.5f, -0.04f, S), K(PELV_Z, 4.0f, 0, S),
    K(HEAD_Z, 0, 0, S), K(HEAD_Z, 0.5f, -0.12f, S), K(HEAD_Z, 1.5f, 0.12f, S), K(HEAD_Z, 2.5f, -0.12f, S), K(HEAD_Z, 3.5f, 0.12f, S), K(HEAD_Z, 4.0f, 0, S),
    K(HEAD_X, 0, 0, S), K(HEAD_X, 0.25f, 0.05f, S), K(HEAD_X, 0.5f, 0, S), K(HEAD_X, 0.75f, 0.05f, S), K(HEAD_X, 1.0f, 0, S), K(HEAD_X, 1.25f, 0.05f, S), K(HEAD_X, 1.5f, 0, S), K(HEAD_X, 1.75f, 0.05f, S), K(HEAD_X, 2.0f, 0, S), K(HEAD_X, 2.25f, 0.05f, S), K(HEAD_X, 2.5f, 0, S), K(HEAD_X, 2.75f, 0.05f, S), K(HEAD_X, 3.0f, 0, S), K(HEAD_X, 3.25f, 0.05f, S), K(HEAD_X, 3.5f, 0, S),
    K(CH_LID_L, 0, 0.3f, S), K(CH_LID_L, 0.4f, 0.5f, S), K(CH_LID_L, 3.6f, 0.5f, S), K(CH_LID_L, 4.0f, 0.3f, S),
    K(CH_LID_R, 0, 0.3f, S), K(CH_LID_R, 0.4f, 0.5f, S), K(CH_LID_R, 3.6f, 0.5f, S), K(CH_LID_R, 4.0f, 0.3f, S),
    K(CH_SMILE, 0, 0.2f, S), K(CH_SMILE, 0.4f, 0.5f, S), K(CH_SMILE, 4.0f, 0.2f, S),
    K(CH_MOUTH, 0, 0, S), K(CH_MOUTH, 0.5f, 0.15f, S), K(CH_MOUTH, 1.0f, 0, S), K(CH_MOUTH, 1.5f, 0.15f, S), K(CH_MOUTH, 2.0f, 0, S), K(CH_MOUTH, 2.5f, 0.15f, S), K(CH_MOUTH, 3.0f, 0, S), K(CH_MOUTH, 3.5f, 0.15f, S), K(CH_MOUTH, 4.0f, 0, S),
    K(CH_MOUTH_KIND, 0, VIS_U, H), K(CH_MOUTH_KIND, 3.8f, VIS_REST, H),
    K(CH_OVERLAY, 0, OV_NOTE, H), K(CH_OVERLAY, 3.7f, OV_NONE, H),
    K(TAIL_Z, 0, 0, S), K(TAIL_Z, 0.5f, 0.4f, S), K(TAIL_Z, 1.5f, -0.4f, S), K(TAIL_Z, 2.5f, 0.4f, S), K(TAIL_Z, 3.5f, -0.4f, S), K(TAIL_Z, 4.0f, 0, S),
};
CLIP(act_hum, "hum", 4.0f, 0);

static const ch_key_t act_chin_tap_keys[] = {
    K(UAR_Z, 0, -0.1f, S), K(UAR_Z, 0.5f, -1.2f, S), K(UAR_Z, 1.9f, -1.2f, S), K(UAR_Z, 2.3f, -0.1f, S),
    K(FAR_X, 0, 0, S), K(FAR_X, 0.5f, -1.95f, S), K(FAR_X, 0.8f, -1.8f, S), K(FAR_X, 1.0f, -1.95f, S), K(FAR_X, 1.3f, -1.8f, S), K(FAR_X, 1.5f, -1.95f, S), K(FAR_X, 1.9f, -1.9f, S), K(FAR_X, 2.3f, 0, S),
    K(HEAD_X, 0, 0, S), K(HEAD_X, 0.5f, -0.16f, S), K(HEAD_X, 1.9f, -0.16f, S), K(HEAD_X, 2.3f, 0, S),
    K(HEAD_Y, 0, 0, S), K(HEAD_Y, 0.5f, 0.25f, S), K(HEAD_Y, 1.9f, 0.25f, S), K(HEAD_Y, 2.3f, 0, S),
    K(CH_GAZE_X, 0, 0, S), K(CH_GAZE_X, 0.4f, 0.5f, S), K(CH_GAZE_X, 2.0f, 0.5f, S), K(CH_GAZE_X, 2.3f, 0, S),
    K(CH_GAZE_Y, 0, 0, S), K(CH_GAZE_Y, 0.4f, 0.9f, S), K(CH_GAZE_Y, 2.0f, 0.9f, S), K(CH_GAZE_Y, 2.3f, 0, S),
    K(CH_LID_L, 0, 0.3f, S), K(CH_LID_L, 0.4f, 0.45f, S), K(CH_LID_L, 2.3f, 0.3f, S),
    K(CH_LID_R, 0, 0.3f, S), K(CH_LID_R, 0.4f, 0.45f, S), K(CH_LID_R, 2.3f, 0.3f, S),
    K(CH_MOUTH, 0, 0, S), K(CH_MOUTH, 0.6f, 0.15f, S), K(CH_MOUTH, 2.0f, 0.15f, S), K(CH_MOUTH, 2.3f, 0, S),
    K(CH_MOUTH_KIND, 0, VIS_U, H), K(CH_MOUTH_KIND, 2.1f, VIS_REST, H),
};
CLIP(act_chin_tap, "chin-tap", 2.3f, 0);

static const ch_key_t act_head_shake_keys[] = {
    K(HEAD_Y, 0, 0, N), K(HEAD_Y, 0.15f, -0.3f, N), K(HEAD_Y, 0.35f, 0.3f, S), K(HEAD_Y, 0.55f, -0.25f, S), K(HEAD_Y, 0.72f, 0.2f, S), K(HEAD_Y, 0.9f, 0, P),
    K(CH_BROW_L, 0, 0, S), K(CH_BROW_L, 0.15f, 0.4f, S), K(CH_BROW_L, 0.9f, 0, S),
    K(CH_BROW_R, 0, 0, S), K(CH_BROW_R, 0.15f, 0.4f, S), K(CH_BROW_R, 0.9f, 0, S),
};
CLIP(act_head_shake, "head-shake", 0.9f, 0);

static const ch_key_t act_sigh_keys[] = {
    K(CHEST_X, 0, 0, S), K(CHEST_X, 0.5f, -0.07f, S), K(CHEST_X, 1.0f, 0.1f, S), K(CHEST_X, 1.5f, 0, S),
    K(CH_SY, 0, 1, S), K(CH_SY, 0.5f, 1.03f, S), K(CH_SY, 1.0f, 0.98f, S), K(CH_SY, 1.5f, 1, S),
    K(HEAD_X, 0, 0, S), K(HEAD_X, 0.5f, -0.08f, S), K(HEAD_X, 1.0f, 0.14f, S), K(HEAD_X, 1.5f, 0, S),
    K(CH_LID_L, 0, 0.3f, S), K(CH_LID_L, 1.0f, 0.65f, S), K(CH_LID_L, 1.5f, 0.3f, S),
    K(CH_LID_R, 0, 0.3f, S), K(CH_LID_R, 1.0f, 0.65f, S), K(CH_LID_R, 1.5f, 0.3f, S),
    K(CH_MOUTH, 0, 0, S), K(CH_MOUTH, 0.9f, 0.3f, S), K(CH_MOUTH, 1.4f, 0, S),
    K(CH_MOUTH_KIND, 0, VIS_O, H), K(CH_MOUTH_KIND, 1.4f, VIS_REST, H),
    K(EARL_Z, 0, 0, S), K(EARL_Z, 1.0f, -0.4f, S), K(EARL_Z, 1.5f, 0, S),
    K(EARR_Z, 0, 0, S), K(EARR_Z, 1.0f, 0.4f, S), K(EARR_Z, 1.5f, 0, S),
};
CLIP(act_sigh, "sigh", 1.5f, 0);

static const ch_key_t act_stretch_keys[] = {
    K(UAL_Z, 0, 0.1f, S), K(UAL_Z, 0.9f, 2.5f, A), K(UAL_Z, 1.7f, 2.5f, S), K(UAL_Z, 2.5f, 0.1f, S),
    K(UAR_Z, 0, -0.1f, S), K(UAR_Z, 0.9f, -2.5f, A), K(UAR_Z, 1.7f, -2.5f, S), K(UAR_Z, 2.5f, -0.1f, S),
    K(CHEST_X, 0, 0, S), K(CHEST_X, 0.9f, -0.1f, S), K(CHEST_X, 1.7f, -0.1f, S), K(CHEST_X, 2.5f, 0, S),
    K(CH_SY, 0, 1, S), K(CH_SY, 0.4f, 0.97f, S), K(CH_SY, 1.0f, 1.06f, S), K(CH_SY, 1.7f, 1.06f, S), K(CH_SY, 2.5f, 1, P),
    K(HEAD_X, 0, 0, S), K(HEAD_X, 0.9f, -0.15f, S), K(HEAD_X, 1.7f, -0.15f, S), K(HEAD_X, 2.5f, 0, S),
    K(CH_LID_L, 0, 0.3f, S), K(CH_LID_L, 0.9f, 1, S), K(CH_LID_L, 1.8f, 1, S), K(CH_LID_L, 2.5f, 0.3f, S),
    K(CH_LID_R, 0, 0.3f, S), K(CH_LID_R, 0.9f, 1, S), K(CH_LID_R, 1.8f, 1, S), K(CH_LID_R, 2.5f, 0.3f, S),
    K(CH_TREMBLE, 0, 0, S), K(CH_TREMBLE, 1.6f, 0, S), K(CH_TREMBLE, 1.8f, 0.5f, S), K(CH_TREMBLE, 2.2f, 0, S),
};
CLIP(act_stretch, "stretch", 2.5f, 0);

static const ch_key_t act_jump_keys[] = {
    K(CH_SY, 0, 1, S), K(CH_SY, 0.15f, 0.85f, S), K(CH_SY, 0.35f, 1.12f, N), K(CH_SY, 0.65f, 1.05f, S), K(CH_SY, 0.72f, 0.9f, N), K(CH_SY, 1.1f, 1, P),
    K(CH_SX, 0, 1, S), K(CH_SX, 0.15f, 1.08f, S), K(CH_SX, 0.35f, 0.95f, N), K(CH_SX, 0.72f, 1.06f, N), K(CH_SX, 1.1f, 1, P),
    K(CH_TY, 0, 0, S), K(CH_TY, 0.15f, -0.02f, S), K(CH_TY, 0.4f, 0.2f, N), K(CH_TY, 0.68f, 0, N),
    K(UAL_Z, 0, 0.1f, S), K(UAL_Z, 0.35f, 2.4f, N), K(UAL_Z, 0.9f, 2.4f, S), K(UAL_Z, 1.2f, 0.1f, S),
    K(UAR_Z, 0, -0.1f, S), K(UAR_Z, 0.35f, -2.4f, N), K(UAR_Z, 0.9f, -2.4f, S), K(UAR_Z, 1.2f, -0.1f, S),
    K(CH_WIDE, 0, 0.6f, N), K(CH_WIDE, 1.0f, 0.6f, S), K(CH_WIDE, 1.2f, 0, S),
    K(CH_MOUTH, 0, 0, S), K(CH_MOUTH, 0.3f, 0.8f, N), K(CH_MOUTH, 0.9f, 0.8f, S), K(CH_MOUTH, 1.2f, 0, S),
    K(CH_MOUTH_KIND, 0, VIS_A, H), K(CH_MOUTH_KIND, 1.1f, VIS_REST, H),
    K(CH_SMILE, 0, 0.3f, S), K(CH_SMILE, 0.3f, 1, S), K(CH_SMILE, 1.2f, 0.5f, S),
    K(EARL_Z, 0, 0, S), K(EARL_Z, 0.4f, -0.5f, N), K(EARL_Z, 0.7f, 0.5f, N), K(EARL_Z, 1.2f, 0, P),
    K(EARR_Z, 0, 0, S), K(EARR_Z, 0.4f, 0.5f, N), K(EARR_Z, 0.7f, -0.5f, N), K(EARR_Z, 1.2f, 0, P),
};
CLIP(act_jump, "jump", 1.2f, 0);

static const ch_key_t act_cry_keys[] = {
    K(CH_TEAR, 0, 0, S), K(CH_TEAR, 0.4f, 1, S), K(CH_TEAR, 2.6f, 1, S), K(CH_TEAR, 3.0f, 0.4f, S),
    K(CH_BROW_L, 0, 0, S), K(CH_BROW_L, 0.3f, -0.9f, S), K(CH_BROW_L, 3.0f, -0.4f, S),
    K(CH_BROW_R, 0, 0, S), K(CH_BROW_R, 0.3f, -0.9f, S), K(CH_BROW_R, 3.0f, -0.4f, S),
    K(CH_SMILE, 0, 0, S), K(CH_SMILE, 0.3f, -1, S), K(CH_SMILE, 3.0f, -0.6f, S),
    K(CH_MOUTH, 0, 0, S), K(CH_MOUTH, 0.4f, 0.5f, S), K(CH_MOUTH, 0.8f, 0.2f, S), K(CH_MOUTH, 1.2f, 0.5f, S), K(CH_MOUTH, 1.6f, 0.2f, S), K(CH_MOUTH, 2.0f, 0.5f, S), K(CH_MOUTH, 2.4f, 0.2f, S), K(CH_MOUTH, 3.0f, 0, S),
    K(CH_LID_L, 0, 0.3f, S), K(CH_LID_L, 0.4f, 0.8f, S), K(CH_LID_L, 3.0f, 0.4f, S),
    K(CH_LID_R, 0, 0.3f, S), K(CH_LID_R, 0.4f, 0.8f, S), K(CH_LID_R, 3.0f, 0.4f, S),
    K(HEAD_X, 0, 0, S), K(HEAD_X, 0.5f, 0.25f, S), K(HEAD_X, 2.6f, 0.25f, S), K(HEAD_X, 3.0f, 0.05f, S),
    K(UAL_Z, 0, 0.1f, S), K(UAL_Z, 0.5f, 1.7f, S), K(UAL_Z, 2.6f, 1.7f, S), K(UAL_Z, 3.0f, 0.1f, S),
    K(UAR_Z, 0, -0.1f, S), K(UAR_Z, 0.5f, -1.7f, S), K(UAR_Z, 2.6f, -1.7f, S), K(UAR_Z, 3.0f, -0.1f, S),
    K(FAL_X, 0, 0, S), K(FAL_X, 0.5f, -1.7f, S), K(FAL_X, 2.6f, -1.7f, S), K(FAL_X, 3.0f, 0, S),
    K(FAR_X, 0, 0, S), K(FAR_X, 0.5f, -1.7f, S), K(FAR_X, 2.6f, -1.7f, S), K(FAR_X, 3.0f, 0, S),
    K(CH_SY, 0, 1, S), K(CH_SY, 0.8f, 0.98f, L), K(CH_SY, 1.0f, 1, L), K(CH_SY, 1.6f, 0.98f, L), K(CH_SY, 1.8f, 1, L), K(CH_SY, 2.4f, 0.98f, L), K(CH_SY, 2.6f, 1, L),
    K(EARL_Z, 0, 0, S), K(EARL_Z, 0.5f, -0.7f, S), K(EARL_Z, 3.0f, -0.3f, S),
    K(EARR_Z, 0, 0, S), K(EARR_Z, 0.5f, 0.7f, S), K(EARR_Z, 3.0f, 0.3f, S),
};
CLIP(act_cry, "cry", 3.0f, 0);

static const ch_key_t act_cheer_keys[] = {
    K(UAL_Z, 0, 0.1f, S), K(UAL_Z, 0.3f, 2.5f, A), K(UAL_Z, 1.6f, 2.5f, S), K(UAL_Z, 2.0f, 0.1f, S),
    K(UAR_Z, 0, -0.1f, S), K(UAR_Z, 0.3f, -2.5f, A), K(UAR_Z, 1.6f, -2.5f, S), K(UAR_Z, 2.0f, -0.1f, S),
    K(CH_TY, 0, 0, N), K(CH_TY, 0.5f, 0.08f, N), K(CH_TY, 0.7f, 0, N), K(CH_TY, 0.9f, 0.08f, N), K(CH_TY, 1.1f, 0, N), K(CH_TY, 1.3f, 0.08f, N), K(CH_TY, 1.5f, 0, N),
    K(CH_WIDE, 0, 0.4f, N), K(CH_WIDE, 1.8f, 0.4f, S), K(CH_WIDE, 2.0f, 0, S),
    K(CH_SMILE, 0, 0.3f, S), K(CH_SMILE, 0.3f, 1, S), K(CH_SMILE, 2.0f, 0.5f, S),
    K(CH_MOUTH, 0, 0, S), K(CH_MOUTH, 0.3f, 0.8f, N), K(CH_MOUTH, 1.6f, 0.8f, S), K(CH_MOUTH, 2.0f, 0, S),
    K(CH_MOUTH_KIND, 0, VIS_A, H), K(CH_MOUTH_KIND, 1.9f, VIS_REST, H),
    K(CH_OVERLAY, 0, OV_EXCLAIM, H), K(CH_OVERLAY, 1.6f, OV_NONE, H),
};
CLIP(act_cheer, "cheer", 2.0f, 0);

static const ch_key_t act_flinch_keys[] = {
    K(CH_SY, 0, 1, N), K(CH_SY, 0.1f, 0.95f, N), K(CH_SY, 0.5f, 1, P),
    K(HEAD_X, 0, 0, N), K(HEAD_X, 0.1f, -0.1f, N), K(HEAD_X, 0.5f, 0, P),
    K(CH_WIDE, 0, 0.5f, N), K(CH_WIDE, 0.5f, 0.5f, S), K(CH_WIDE, 0.8f, 0, S),
    K(CH_GAZE_X, 0, 0, N), K(CH_GAZE_Y, 0, 0, N),
    K(EARL_Z, 0, 0, N), K(EARL_Z, 0.1f, 0.5f, N), K(EARL_Z, 0.8f, 0, P),
    K(EARR_Z, 0, 0, N), K(EARR_Z, 0.1f, -0.5f, N), K(EARR_Z, 0.8f, 0, P),
};
CLIP(act_flinch, "flinch", 0.8f, 0);

/* ------------------------------------------------------------------ lookup */

const ch_clip_t *ch_clip_base(int state, int emotion)
{
    switch (state) {
    case ST_LISTEN: return &base_listen;
    case ST_THINK:  return &base_think;
    case ST_SLEEP:  return &base_sleep;
    case ST_HAPPY:  return &base_happy;
    case ST_TALK:
        switch (emotion) {
        case EMO_HAPPY:   return &base_talk_happy;
        case EMO_EXCITED: return &base_talk_excited;
        case EMO_ANGRY:   return &base_talk_angry;
        case EMO_SCARED:  return &base_talk_scared;
        case EMO_SAD:     return &base_talk_sad;
        case EMO_SHY:     return &base_talk_shy;
        case EMO_SMUG:    return &base_talk_smug;
        case EMO_SLEEPY:  return &base_talk_sleepy;
        default:          return &base_talk;
        }
    case ST_IDLE:
    default:
        return &base_idle;
    }
}

const ch_clip_t *ch_clip_action(int action)
{
    switch (action) {
    case ACT_YAWN:         return &act_yawn;
    case ACT_STARTLE:      return &act_startle;
    case ACT_WAKE:         return &act_wake;
    case ACT_SCRATCH_HEAD: return &act_scratch_head;
    case ACT_BELLY_RUB:    return &act_belly_rub;
    case ACT_WAVE:         return &act_wave;
    case ACT_HIDE:         return &act_hide;
    case ACT_LAUGH:        return &act_laugh;
    case ACT_SHY:          return &act_shy;
    case ACT_EAT:          return &act_eat;
    case ACT_DOZE:         return &act_doze;
    case ACT_STOMP:        return &act_stomp;
    case ACT_POINT:        return &act_point;
    case ACT_LICK:         return &act_lick;
    case ACT_SHIVER:       return &act_shiver;
    case ACT_LOOK_AROUND:  return &act_look_around;
    case ACT_HUM:          return &act_hum;
    case ACT_CHIN_TAP:     return &act_chin_tap;
    case ACT_NOD:          return &act_nod;
    case ACT_HEAD_SHAKE:   return &act_head_shake;
    case ACT_SIGH:         return &act_sigh;
    case ACT_STRETCH:      return &act_stretch;
    case ACT_JUMP:         return &act_jump;
    case ACT_CRY:          return &act_cry;
    case ACT_CHEER:        return &act_cheer;
    case ACT_FLINCH:       return &act_flinch;
    default:               return NULL;
    }
}
