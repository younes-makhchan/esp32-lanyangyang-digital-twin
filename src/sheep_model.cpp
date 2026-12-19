#include "sheep_model.h"

#include <math.h>
#include <string.h>

#include "r3d_port.h"
#include "model_data.h"
#include "cake_data.h"

/* Rotations are about the joint, in model axes: x = nod (+ forward, the model faces +z), y = turn, z = tilt
 * (+ raises the left arm, which is at +x). */
#define MB(name) (s_bone0 + SHEEP_MDL_B_##name)

static int       s_bone0 = 0;
static int       s_joint[J_COUNT];                  /* r3d bone per logical joint, -1 = the model has none */
static int       s_cake = -1;                       /* the cake that falls from the sky (ACT_CAKE), on the root */
static int       s_cake_tri0 = -1, s_cake_bites = 0;  /* its first triangle; bites shown (triangles hidden) */
static int       s_plate = -1;                        /* the white plate: its own bone, it stays in his hands */
static int       s_tube[2][2] = { { -1, -1 }, { -1, -1 } };   /* [side][upper arm, forearm]: the arm tubes' bones */
static float     s_rim[2][3];                         /* where his palms hold the plate (left, right rim) */
static float     s_rim_w = 0;                         /* how much they hold it (0 = the clip's arms) */
static int       s_cake_inside = -1;                  /* the sponge seen through a bite */
static int       s_bubble = -1, s_brow[2] = { -1, -1 }, s_tear[2] = { -1, -1 }, s_sweat = -1, s_drool = -1;
static uint16_t *s_tex = NULL;                      /* RAM copy of the texture: face patches are copied into it */
static int       s_eye_cur = -1, s_brow_cur = -1, s_mouth_cur = -1;
static int       s_force[3] = { -1, -1, -1 };      /* eye, brow, mouth forced (tests, preview); -1 = auto */

#ifndef SHEEP_MDL_RIG
/* Until the converter frees the arms from the body wool, big arm angles pull the wool out. */
#define ARM_Z_MAX 0.30f
#define FOREARM_X_MIN -1.0f
#endif

#ifdef SHEEP_MDL_FACE
static void apply_patches(const sheep_mdl_patch_t *p, int n, int variant)
{
    if (!s_tex) return;
    for (int i = 0; i < n; i++) {
        const uint16_t *src = sheep_mdl_patch_px + p[i].px + (uint32_t)variant * p[i].w * p[i].h;
        for (int y = 0; y < p[i].h; y++)
            memcpy(s_tex + (p[i].y + y) * SHEEP_MDL_TEX + p[i].x, src + y * p[i].w, p[i].w * 2);
    }
}
#endif

/** The face pictures (scripts/glb_to_model.py EYE_/BROW_/MOUTH_VARIANTS; enum in sheep_model.h). */
static void set_face(int eye, int brow, int mouth)
{
#ifdef SHEEP_MDL_FACE
    if (s_force[0] >= 0) eye = s_force[0];
    if (s_force[1] >= 0) brow = s_force[1];
    if (s_force[2] >= 0) mouth = s_force[2];
    if (eye >= SHEEP_MDL_EYE_VARIANTS) eye = 0;
    if (mouth >= SHEEP_MDL_MOUTH_VARIANTS) mouth = 0;
    if (eye != s_eye_cur)     { apply_patches(sheep_mdl_eye_patch, SHEEP_MDL_EYE_PATCHES, eye);       s_eye_cur = eye; }
#ifdef SHEEP_MDL_BROW_VARIANTS
    if (brow >= SHEEP_MDL_BROW_VARIANTS) brow = 0;
    if (brow != s_brow_cur)   { apply_patches(sheep_mdl_brow_patch, SHEEP_MDL_BROW_PATCHES, brow);    s_brow_cur = brow; }
#else
    (void)brow;
#endif
    if (mouth != s_mouth_cur) { apply_patches(sheep_mdl_mouth_patch, SHEEP_MDL_MOUTH_PATCHES, mouth); s_mouth_cur = mouth; }
#else
    (void)eye; (void)brow; (void)mouth;
#endif
}

void sheep_model_hands(float out[6])
{
#ifdef SHEEP_MDL_PALM_RGB
    for (int i = 0; i < 2; i++) {
        const float c[3] = { SHEEP_MDL_PALM_X(i), SHEEP_MDL_PALM_Y(i), SHEEP_MDL_PALM_Z(i) };
        r3d_bone_apply(i == 0 ? MB(HAND_L) : MB(HAND_R), c, out + 3 * i);
    }
#else
    for (int i = 0; i < 6; i++) out[i] = 0;
#endif
}

static const float *cake_point(int i);

void sheep_model_rim(float out[7])
{
    for (int i = 0; i < 2; i++) for (int k = 0; k < 3; k++) out[3 * i + k] = s_rim[i][k];
    out[6] = s_rim_w;
}

void sheep_model_debug_points(float out[6])
{
    /* his mouth now (on the head bone) and the cake's bottom centre now (tests) */
#ifdef SHEEP_MDL_FACE
    const float m[3] = { 0, SHEEP_MDL_MOUTH_Y, SHEEP_MDL_NOSE_Z };
    r3d_bone_apply(MB(HEAD), m, out);
#endif
    const float *h = cake_point(1);
    const float c[3] = { h[0], h[1] - 0.08f, h[2] };
    r3d_bone_apply(s_cake, c, out + 3);
}

void sheep_model_force_face(int eye, int brow, int mouth)
{
    s_force[0] = eye; s_force[1] = brow; s_force[2] = mouth;
}

/** Where the cake is at CH_CAKE = 0 (above the screen), 1 (in his hands, in front of the chest), 2 (at his mouth). */
static const float *cake_point(int i)
{
#ifdef SHEEP_MDL_FACE
    static const float p[3][3] = {
        { 0, SHEEP_MDL_MAX_Y + 0.45f, 0.36f },
        { 0, 0.52f, 0.34f },
        { 0, SHEEP_MDL_MOUTH_Y - 0.05f, SHEEP_MDL_NOSE_Z + 0.06f },
    };
#else
    static const float p[3][3] = { { 0, 2.15f, 0.36f }, { 0, 0.52f, 0.34f }, { 0, 0.78f, 0.55f } };
#endif
    return p[i < 0 ? 0 : i > 2 ? 2 : i];
}

/** A small sphere on its own bone, scaled to nothing when off. */
static int part(int parent, uint32_t color, float x, float y, float z, float r)
{
    int b = r3d_bone(parent, x, y, z);
    const int m = r3d_material(color, true);
    const float c[3] = { x, y, z }, rr[3] = { r, r, r };
    r3d_ellipsoid(b, m, c, rr, NULL, 6, 10, -90, false);
    return b;
}

bool sheep_model_build(int screen_w, int screen_h)
{
    if (!r3d_init(9000, 12000, screen_w, screen_h)) return false;

    s_bone0 = -1;
    for (int b = 0; b < SHEEP_MDL_BONES; b++) {
        int parent = sheep_mdl_bone_parent[b];
        int id = r3d_bone(parent >= 0 ? s_bone0 + parent : -1,
                          sheep_mdl_bone_pivot[b][0], sheep_mdl_bone_pivot[b][1], sheep_mdl_bone_pivot[b][2]);
        if (b == 0) s_bone0 = id;
    }
    int tl = 0;
    while ((1 << tl) < SHEEP_MDL_TEX) tl++;
    const size_t tex_bytes = SHEEP_MDL_TEX * SHEEP_MDL_TEX * 2;
    s_tex = (uint16_t *)R3D_ALLOC(tex_bytes);
    if (s_tex) memcpy(s_tex, sheep_mdl_texture, tex_bytes);
    r3d_ink(0x3A2A22, false);                /* no ink lines: the user did not like the dark edges (2026-12-13) */
    const int tri0 = r3d_tri_count();
    r3d_mesh(sheep_mdl_pos, sheep_mdl_nrm, sheep_mdl_uv, sheep_mdl_skin, SHEEP_MDL_VERTS,
             sheep_mdl_tri, SHEEP_MDL_TRIS, s_bone0, s_tex ? s_tex : sheep_mdl_texture, tl, false);
#ifdef SHEEP_MDL_PLUG_RGB
    /* the wool around the arm holes is drawn from inside too: through the slit, at a slant, you see the
       inside of the coat (a shade darker), not the screen behind his back */
    {
        const int inside = r3d_material(SHEEP_MDL_PLUG_RGB & 0xE8E8E8, false);
        static const uint8_t limb[] = { SHEEP_MDL_B_UPPERARM_L, SHEEP_MDL_B_FOREARM_L, SHEEP_MDL_B_WRIST_L, SHEEP_MDL_B_HAND_L,
                                        SHEEP_MDL_B_UPPERARM_R, SHEEP_MDL_B_FOREARM_R, SHEEP_MDL_B_WRIST_R, SHEEP_MDL_B_HAND_R };
        int n = 0;
        for (int t = 0; t < SHEEP_MDL_TRIS; t++) {
            float x = 0, y = 0;
            bool arm = false;                        /* the body's wool only: never the arms and hands */
            for (int k = 0; k < 3; k++) {
                const int v = sheep_mdl_tri[t][k];
                x += sheep_mdl_pos[v][0]; y += sheep_mdl_pos[v][1];
                for (unsigned j = 0; j < sizeof(limb); j++)
                    if (sheep_mdl_skin[v][0] == limb[j] || (sheep_mdl_skin[v][1] == limb[j] && sheep_mdl_skin[v][2] < 255)) arm = true;
            }
            x /= 3; y /= 3;
            if (!arm && fabsf(x) > 0.10f && y > 0.28f && y < 0.66f) { r3d_tri_inside(tri0 + t, inside); n++; }
        }
        R3D_LOG("[sheep] %d triangles drawn from inside too\n", n);
    }
#endif

    for (int j = 0; j < J_COUNT; j++) s_joint[j] = -1;
    s_joint[J_ROOT] = MB(ROOT);
    s_joint[J_PELVIS] = MB(PELVIS);
    s_joint[J_CHEST] = MB(CHEST);
    s_joint[J_NECK] = MB(NECK);
    s_joint[J_HEAD] = MB(HEAD);
    s_joint[J_UAL] = MB(UPPERARM_L);
    s_joint[J_UAR] = MB(UPPERARM_R);
    s_joint[J_FAL] = MB(FOREARM_L);
    s_joint[J_FAR] = MB(FOREARM_R);
    s_joint[J_HAND_L] = MB(HAND_L);
    s_joint[J_HAND_R] = MB(HAND_R);
#ifdef SHEEP_MDL_B_JAW
    s_joint[J_JAW] = MB(JAW);
#endif
#ifdef SHEEP_MDL_B_EAR_L
    s_joint[J_EAR_L] = MB(EAR_L);
    s_joint[J_EAR_R] = MB(EAR_R);
#endif
#ifdef SHEEP_MDL_B_TAIL
    s_joint[J_TAIL] = MB(TAIL);
#endif
#ifdef SHEEP_MDL_B_CURL
    s_joint[J_CURL] = MB(CURL);
#endif

#ifdef SHEEP_MDL_RIG
#ifdef SHEEP_MDL_PLUGS
    /* wool plugs inside the body, just behind the holes that cutting the arms free left in the wool
       (black on the black screen). Behind, not over: the arm lies in the slit and stays visible.
       Unlit: an even shade of wool in the slit. Measured from the holes by the converter. */
    {
        static const float plug[SHEEP_MDL_PLUGS][6] = SHEEP_MDL_PLUG_DATA;
        const int wool = r3d_material(SHEEP_MDL_PLUG_RGB, false);
        for (int i = 0; i < SHEEP_MDL_PLUGS; i++)
            r3d_ellipsoid(MB(CHEST), wool, plug[i], plug[i] + 3, NULL, 6, 10, -90, false);
#ifdef SHEEP_MDL_CORE
        /* and the whole inside of the body: wherever a gap opens when an arm moves, wool, never black */
        static const float core[6] = SHEEP_MDL_CORE;
        r3d_ellipsoid(MB(CHEST), wool, core, core + 3, NULL, 8, 12, -90, false);
#endif
    }
#endif
#ifdef SHEEP_MDL_PALM_RGB
    /* palms: Meshy curled the hands into loose rings, so with the arm up you saw through the hand.
       A skin-coloured palm on each hand bone fills it (centre and size measured by the converter). */
    {
        const int skin = r3d_material(SHEEP_MDL_PALM_RGB, true);
        for (int i = 0; i < 2; i++) {
            const float c[3] = { SHEEP_MDL_PALM_X(i), SHEEP_MDL_PALM_Y(i), SHEEP_MDL_PALM_Z(i) };
            const float r[3] = { SHEEP_MDL_PALM_RX(i), SHEEP_MDL_PALM_RY(i), SHEEP_MDL_PALM_RZ(i) };
            r3d_ellipsoid(i == 0 ? MB(HAND_L) : MB(HAND_R), skin, c, r, NULL, 6, 10, -90, false);
        }
        /* arms: Meshy left only a stub under the wool (upper arm 20 triangles, forearm 16), so a stretched
           arm (yawn, wave) showed a gap between the body and the hand. A skin-coloured tube on the upper arm
           (from inside the shoulder wool) and on the forearm (to the wrist) keeps the arm whole in every pose. */
        static const uint8_t seg[2][2][2] = {          /* [side][segment]: bone, next bone */
            { { SHEEP_MDL_B_UPPERARM_L, SHEEP_MDL_B_FOREARM_L }, { SHEEP_MDL_B_FOREARM_L, SHEEP_MDL_B_HAND_L } },
            { { SHEEP_MDL_B_UPPERARM_R, SHEEP_MDL_B_FOREARM_R }, { SHEEP_MDL_B_FOREARM_R, SHEEP_MDL_B_HAND_R } } };
        for (int i = 0; i < 2; i++)
            for (int g = 0; g < 2; g++) {
                const float *a = sheep_mdl_bone_pivot[seg[i][g][0]], *b = sheep_mdl_bone_pivot[seg[i][g][1]];
                float d[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
                const float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                const float ext = g == 0 ? 0.08f : 0.03f;                   /* up into the shoulder / over the elbow */
                const float c[3] = { 0.5f * (a[0] + b[0]) - d[0] / len * ext * 0.5f,
                                     0.5f * (a[1] + b[1]) - d[1] / len * ext * 0.5f,
                                     0.5f * (a[2] + b[2]) - d[2] / len * ext * 0.5f };
                const float rad = g == 0 ? 0.042f : 0.036f;
                const float r[3] = { rad, 0.5f * (len + ext) + 0.6f * rad, rad };
                const float rot[3] = { 0, 0, atan2f(d[0], -d[1]) * 57.29578f };   /* the long axis along the bone */
                const int arm = MB(UPPERARM_L) - SHEEP_MDL_B_UPPERARM_L + seg[i][g][0];
                s_tube[i][g] = r3d_bone(arm, a[0], a[1], a[2]);   /* scaled along y when the arm stretches */
                r3d_ellipsoid(s_tube[i][g], skin, c, r, rot, 5, 10, -90, false);
            }
    }
#endif
#endif
#ifdef SHEEP_MDL_FACE
    const float nx = SHEEP_MDL_NOSE_X, ny = SHEEP_MDL_NOSE_Y, nz = SHEEP_MDL_NOSE_Z;
    /* the snot bubble for sleeping, at the nose */
    s_bubble = part(MB(HEAD), 0xA9DEF9, nx + 0.05f, ny - 0.05f, nz + 0.06f, 0.06f);
    /* brows: the arched ones painted on the model are his brows. The straight 3D bars that used to
       sit under them (s_brow) are gone: two pairs of brows, and asleep the bars fell onto the closed
       eyes like heavy lids. s_brow stays -1, so CH_BROW_* move nothing for now. */
    for (int i = 0; i < 2; i++) {
        float ex = SHEEP_MDL_EYE_X(i), ez = SHEEP_MDL_EYE_Z(i) + 0.012f;
        /* a tear under each eye */
        s_tear[i] = part(MB(HEAD), 0x7CC4F8, ex + (i == 0 ? -0.045f : 0.045f), SHEEP_MDL_EYE_Y(i) - 0.085f, ez - 0.01f, 0.022f);
    }
    s_sweat = part(MB(HEAD), 0x9AD4FF, SHEEP_MDL_EYE_X(1) + 0.11f, SHEEP_MDL_EYE_Y(1) + 0.12f, SHEEP_MDL_EYE_Z(1) - 0.05f, 0.026f);
    s_drool = part(MB(HEAD), 0xBFE6FF, 0.035f, SHEEP_MDL_MOUTH_Y - 0.055f, nz - 0.02f, 0.018f);
#endif
    /* the cake: Lan Yangyang's grass cake (青草蛋糕), models/dangao.glb -> scripts/cake_to_model.py -> cake_data.c:
       two green tiers with grass blades, on a white plate, flat cartoon colours. Built at "in his hands"
       (the plate just below his hands' point); CH_CAKE moves it (above the screen -> hands -> mouth),
       CH_CAKE_SIZE takes the bites (1 -> 0.7 -> 0.42 -> 0: the triangles of each bite are hidden). */
    {
        const float *h = cake_point(1);
        s_cake = r3d_bone(MB(ROOT), h[0], h[1], h[2]);
        s_plate = r3d_bone(MB(ROOT), h[0], h[1], h[2]);
        int mats[CAKE_NCOL];
        for (int c = 0; c < CAKE_NCOL; c++) mats[c] = r3d_material(cake_palette[c], true);
        s_cake_inside = r3d_material(CAKE_INSIDE, true);
        static float pos[CAKE_NV > PLATE_NV ? CAKE_NV : PLATE_NV][3];   /* (r3d copies them) */
        for (int i = 0; i < PLATE_NV; i++)
            for (int k = 0; k < 3; k++) pos[i][k] = h[k] + plate_pos[i][k] - (k == 1 ? 0.08f : 0);
        r3d_flat_mesh(s_plate, pos, plate_nrm, PLATE_NV, plate_tri, PLATE_NT, plate_col, mats, false);
        for (int i = 0; i < CAKE_NV; i++)
            for (int k = 0; k < 3; k++) pos[i][k] = h[k] + cake_pos[i][k] - (k == 1 ? 0.08f : 0);
        s_cake_tri0 = r3d_flat_mesh(s_cake, pos, cake_nrm, CAKE_NV, cake_tri, CAKE_NT, cake_col, mats, false);
        s_cake_bites = 0;
    }
    s_eye_cur = s_brow_cur = s_mouth_cur = -1;
    set_face(FACE_EYE_DOT, FACE_BROW_NORMAL, FACE_MOUTH_CLOSED);
    R3D_LOG("[sheep] model: %d vertices, %d triangles, %d bones\n", r3d_vert_count(), r3d_tri_count(), r3d_bone_count());
    return true;
}

static void pose_joint(int j, const ch_pose_t *p, float sx, float sy, float sz)
{
    int b = s_joint[j];
    if (b < 0) return;
    float rx = p->v[CH_R(j, 0)], ry = p->v[CH_R(j, 1)], rz = p->v[CH_R(j, 2)];
#ifndef SHEEP_MDL_RIG
    if (j == J_UAL || j == J_UAR) { if (rz > ARM_Z_MAX) rz = ARM_Z_MAX; if (rz < -ARM_Z_MAX) rz = -ARM_Z_MAX; }
    if ((j == J_FAL || j == J_FAR) && rx < FOREARM_X_MIN) rx = FOREARM_X_MIN;
#else
    /* His arms are short and the head is huge: an arm raised above the shoulder disappears behind the head.
     * Past "arm out" the raise turns into "arm forward", so the hands stay in front of the body. */
    if (j == J_UAL || j == J_UAR) {
        const float knee = 1.25f;
        float a = fabsf(rz);
        if (a > knee) {
            float ex = a - knee;
            rz = (rz > 0 ? 1 : -1) * (knee + 0.35f * ex);
            rx -= 0.95f * ex;
        }
    }
#endif
    r3d_bone_pose(b, rx, ry, rz, sx, sy, sz);
}

static void scaled(int b, float s)
{
    if (b < 0) return;
    float k = s < 0.02f ? 0.001f : s;
    r3d_bone_pose(b, 0, 0, 0, k, k, k);
}

/* ------------------------------------------------------------------ arms that reach
 * His arms are short (shoulder -> palm ~0.20) and his wool torso is deep (~0.30 in front of the shoulders),
 * so a hand that has to go in front of him went through the wool. Each frame, for each arm: if a hand has
 * a target (the cake plate's rim) or the clip's pose puts the hand / forearm inside the wool, a small
 * solver adjusts the upper arm (3 angles), the elbow, a stretch (the arm gets up to 1.8x longer, cartoon
 * squash and stretch, up to 1.9x) and a slide of the shoulder forward (hidden inside the wool), staying close to the
 * clip's pose. The body springs (character.c) smooth the clip; the stretch is eased here. */

/* The wool torso, slice by slice from y 0.20 (every 0.05): half width, centre z, half depth (measured from
 * the model's pelvis / spine / chest vertices, plus a margin). */
#define WOOL_Y0 0.20f
#define WOOL_DY 0.05f
static const float s_wool[][3] = {
    { 0.20f, 0.08f, 0.24f }, { 0.24f, 0.084f, 0.28f }, { 0.35f, 0.085f, 0.30f }, { 0.36f, 0.086f, 0.30f },
    { 0.32f, 0.085f, 0.28f }, { 0.33f, 0.085f, 0.24f }, { 0.33f, 0.084f, 0.23f }, { 0.30f, 0.083f, 0.21f },
    { 0.22f, 0.07f, 0.15f }, { 0.08f, 0.05f, 0.06f },
};
#define WOOL_N ((int)(sizeof(s_wool) / sizeof(s_wool[0])))

/** How deep @p q is inside the wool: 0 outside, up to 1 at the centre. */
static float wool_depth(const float q[3])
{
    const float f = (q[1] - WOOL_Y0) / WOOL_DY;
    if (f < 0 || f >= WOOL_N - 1) return 0;
    const int i = (int)f;
    const float u = f - i;
    float w[3];
    for (int k = 0; k < 3; k++) w[k] = s_wool[i][k] + (s_wool[i + 1][k] - s_wool[i][k]) * u;
    const float dx = q[0] / w[0], dz = (q[2] - w[1]) / w[2];
    const float r2 = dx * dx + dz * dz;
    return r2 < 1 ? 1 - sqrtf(r2) : 0;
}

typedef struct { int ua, fa, wr, hand, side; } arm_t;
static float s_stretch[2] = { 1, 1 }, s_slide[2] = { 0, 0 };   /* eased per arm */

/** Poses the arm: upper arm angles q[0..2], elbow q[3], stretch q[4], slide q[5]; fa_y/fa_z from the clip. */
static void arm_set(const arm_t *a, const float *q, float fa_y, float fa_z)
{
    const float *pu = sheep_mdl_bone_pivot[a->ua - s_bone0], *pf = sheep_mdl_bone_pivot[a->fa - s_bone0];
    const float *pw = sheep_mdl_bone_pivot[a->wr - s_bone0];
    const float st = q[4] - 1;
    r3d_bone_pose(a->ua, q[0], q[1], q[2], 1, 1, 1);
    r3d_bone_translate(a->ua, 0, 0, q[5]);
    r3d_bone_pose(a->fa, q[3], fa_y, fa_z, 1, 1, 1);
    r3d_bone_translate(a->fa, st * (pf[0] - pu[0]), st * (pf[1] - pu[1]), st * (pf[2] - pu[2]));
    r3d_bone_translate(a->wr, st * (pw[0] - pf[0]), st * (pw[1] - pf[1]), st * (pw[2] - pf[2]));
    for (int g = 0; g < 2; g++)
        if (s_tube[a->side][g] >= 0) r3d_bone_pose(s_tube[a->side][g], 0, 0, 0, 1, q[4], 1);
}

/** Forward: the palm, the elbow, the middle of the forearm (model space) for this pose. */
static void arm_points(const arm_t *a, float palm[3], float elbow[3], float mid[3])
{
    r3d_bones_update_range(a->ua, a->hand);
#ifdef SHEEP_MDL_PALM_RGB
    const float c[3] = { SHEEP_MDL_PALM_X(a->side), SHEEP_MDL_PALM_Y(a->side), SHEEP_MDL_PALM_Z(a->side) };
#else
    const float *c = sheep_mdl_bone_pivot[a->hand - s_bone0];
#endif
    r3d_bone_apply(a->hand, c, palm);
    r3d_bone_apply(a->fa, sheep_mdl_bone_pivot[a->fa - s_bone0], elbow);
    for (int k = 0; k < 3; k++) mid[k] = 0.5f * (palm[k] + elbow[k]);
}

static float arm_cost(const arm_t *a, const float *q, const float *q0, const float *goal, float goal_w,
                      float fa_y, float fa_z)
{
    float palm[3], elbow[3], mid[3];
    arm_set(a, q, fa_y, fa_z);
    arm_points(a, palm, elbow, mid);
    float e = 0;
    if (goal_w > 0) for (int k = 0; k < 3; k++) e += goal_w * (palm[k] - goal[k]) * (palm[k] - goal[k]) * 100;
    const float pen = wool_depth(palm) + wool_depth(mid) + 0.5f * wool_depth(elbow);
    e += 40 * pen * pen + 4 * pen;
    for (int k = 0; k < 4; k++) e += 0.02f * (q[k] - q0[k]) * (q[k] - q0[k]);   /* stay close to the clip */
    e += 0.3f * (q[4] - 1) * (q[4] - 1) + 2 * q[5] * q[5];                        /* stretch / slide only if needed */
    if (goal_w > 0) e += goal_w * 0.25f * (q[3] + 1.1f) * (q[3] + 1.1f);        /* holding: a soft bend at the elbow, not a straight stick */
    return e;
}

/** Solves one arm (coordinate search: few, cheap steps) and poses it. */
static void arm_solve(const arm_t *a, const float *q0, float fa_y, float fa_z, const float *goal, float goal_w, float dt)
{
    static const float lo[6] = { -3.0f, -2.0f, -2.2f, -2.6f, 1.0f, 0.0f }, hi[6] = { 1.2f, 2.0f, 2.2f, 0.2f, 1.9f, 0.14f };
    float q[6], step[6] = { 0.3f, 0.3f, 0.3f, 0.3f, 0.15f, 0.04f };
    for (int k = 0; k < 4; k++) q[k] = q0[k];
    q[4] = s_stretch[a->side]; q[5] = s_slide[a->side];                     /* start from last frame's reach */
    float best = arm_cost(a, q, q0, goal, goal_w, fa_y, fa_z);
    for (int it = 0; it < 7; it++) {
        bool better = false;
        for (int k = 0; k < 6; k++)
            for (int sgn = -1; sgn <= 1; sgn += 2) {
                const float old = q[k];
                q[k] = old + sgn * step[k];
                if (q[k] < lo[k]) q[k] = lo[k];
                if (q[k] > hi[k]) q[k] = hi[k];
                const float c = arm_cost(a, q, q0, goal, goal_w, fa_y, fa_z);
                if (c < best) { best = c; better = true; }
                else q[k] = old;
            }
        if (!better) for (int k = 0; k < 6; k++) step[k] *= 0.5f;
    }
    /* the reach (stretch, slide) eases (no pop); the angles are this frame's answer */
    const float ke = 1 - expf(-dt / 0.12f);
    s_stretch[a->side] += (q[4] - s_stretch[a->side]) * ke;
    s_slide[a->side] += (q[5] - s_slide[a->side]) * ke;
    q[4] = s_stretch[a->side]; q[5] = s_slide[a->side];
    arm_set(a, q, fa_y, fa_z);
    r3d_bones_update_range(a->ua, a->hand);
}

/** After the clip posed the arms: fix them (targets, the wool). */
static void arms_fix(const ch_pose_t *p, float dt)
{
#ifdef SHEEP_MDL_RIG
    r3d_bones_update();
    const arm_t arms[2] = { { MB(UPPERARM_L), MB(FOREARM_L), MB(WRIST_L), MB(HAND_L), 0 },
                            { MB(UPPERARM_R), MB(FOREARM_R), MB(WRIST_R), MB(HAND_R), 1 } };
    for (int i = 0; i < 2; i++) {
        const arm_t *a = &arms[i];
        const int ju = i == 0 ? J_UAL : J_UAR, jf = i == 0 ? J_FAL : J_FAR;
        /* the clip's pose, as pose_joint() gave it (with the raised-arm-goes-forward rule) */
        float rx = p->v[CH_R(ju, 0)], ry = p->v[CH_R(ju, 1)], rz = p->v[CH_R(ju, 2)];
        const float knee = 1.25f, aa = fabsf(rz);
        if (aa > knee) { const float ex = aa - knee; rz = (rz > 0 ? 1 : -1) * (knee + 0.35f * ex); rx -= 0.95f * ex; }
        const float q0[6] = { rx, ry, rz, p->v[CH_R(jf, 0)], 1, 0 };
        const float fa_y = p->v[CH_R(jf, 1)], fa_z = p->v[CH_R(jf, 2)];
        const float *goal = s_rim[i];
        const float gw = s_rim_w;
        float palm[3], elbow[3], mid[3];
        float qc[6] = { q0[0], q0[1], q0[2], q0[3], s_stretch[i], s_slide[i] };
        arm_set(a, qc, fa_y, fa_z);
        arm_points(a, palm, elbow, mid);
        const bool inside = wool_depth(palm) > 0 || wool_depth(mid) > 0;
        if (gw > 0.001f || inside || s_stretch[i] > 1.01f || s_slide[i] > 0.002f)
            arm_solve(a, q0, fa_y, fa_z, goal, gw, dt);
    }
#else
    (void)p; (void)dt;
#endif
}

/** The cake and its plate: falling along the path, then in front of his tummy (CH_CAKE 1), then under his
 *  mouth (2). The plate's back almost touches the wool; his palms hold its two sides (s_rim, the solver). */
static void cake_place(const float *v)
{
    s_rim_w = 0;
    if (s_cake < 0) return;
    /* CH_CAKE_SIZE (the clip): 1 -> 0.7 -> 0.42 three bites, 0.42 -> 0.05 the gulp (the rest of the cake
     * shrinks into his mouth), 0.05 -> 0 he puts the empty plate away (it shrinks). */
    const float size = v[CH_CAKE_SIZE];
    float k = v[CH_CAKE];
    const int bites = size > 0.85f ? 0 : size > 0.56f ? 1 : 2;
    if (bites != s_cake_bites && s_cake_tri0 >= 0) {
        s_cake_bites = bites;
        for (int t = 0; t < CAKE_NT; t++) {
            const int gone = cake_gone[t];
            r3d_tri_hide(s_cake_tri0 + t, gone && gone <= bites);
            r3d_tri_inside(s_cake_tri0 + t, bites && gone ? s_cake_inside : -1);
        }
    }
    const float g = size >= 0.42f ? 1 : size <= 0.05f ? 0 : (size - 0.05f) / 0.37f;   /* the gulp */
    const float pl = size >= 0.05f ? 1 : size / 0.05f;                                   /* the plate */
    if (k < 0) k = 0;
    if (k > 2) k = 2;
    /* the path of the plate's bottom centre: above the screen -> in front of his tummy -> under his mouth */
    const float R = 0.19f;                                                    /* the plate's radius */
    const float *top = cake_point(0), *h = cake_point(1);
    const float hold_pt[3] = { 0, 0.42f, 0.30f + R * 0.95f };                 /* the back just at the wool */
#ifdef SHEEP_MDL_FACE
    const float mouth_pt[3] = { 0, SHEEP_MDL_MOUTH_Y + 0.02f - CAKE_HEIGHT, SHEEP_MDL_NOSE_Z + 0.03f };
#else
    const float mouth_pt[3] = { 0, 0.56f, 0.55f };
#endif
    const float *a = k < 1 ? top : hold_pt, *b = k < 1 ? hold_pt : mouth_pt;
    const float u = k < 1 ? k : k - 1;
    /* the fall comes in fast (it shows at once when the phone sends it) and slows into his hands;
     * the way to the mouth is eased at both ends */
    const float e = k < 1 ? u * (2 - u) : u * u * (3 - 2 * u);
    const float bot[3] = { a[0] + (b[0] - a[0]) * e, a[1] + (b[1] - a[1]) * e, a[2] + (b[2] - a[2]) * e };
    const float spin = (1 - (k < 1 ? k : 1)) * 3.0f;                          /* it tumbles a little while falling */
    const float tx = bot[0] - h[0], ty = bot[1] - (h[1] - 0.08f), tz = bot[2] - h[2];   /* built at h, bottom at h-0.08 */
    if (size < 0.001f && k < 0.001f) {
        r3d_bone_pose(s_cake, 0, 0, 0, 0.001f, 0.001f, 0.001f);
        r3d_bone_pose(s_plate, 0, 0, 0, 0.001f, 0.001f, 0.001f);
        return;
    }
    if (g <= 0.001f) r3d_bone_pose(s_cake, 0, 0, 0, 0.001f, 0.001f, 0.001f);
    else {
        r3d_bone_pose(s_cake, 0.25f * spin, spin, 0, g, g, g);
        r3d_bone_translate(s_cake, tx, ty + (1 - g) * (CAKE_HEIGHT - 0.08f), tz);   /* the gulp: towards its top */
    }
    if (pl <= 0.001f) r3d_bone_pose(s_plate, 0, 0, 0, 0.001f, 0.001f, 0.001f);
    else {
        r3d_bone_pose(s_plate, 0.25f * spin, spin, 0, pl, pl, pl);
        r3d_bone_translate(s_plate, tx, ty, tz);
    }
    /* the palms: on the plate's left and right rim, a little behind the middle (shorter reach), from the
     * catch (CH_CAKE 0.85) until he puts the empty plate away */
    const float hold = (k < 0.85f ? 0 : k > 1 ? 1 : (k - 0.85f) / 0.15f) * (pl < 1 ? pl : 1);
    s_rim_w = hold * hold * (3 - 2 * hold);
    for (int i = 0; i < 2; i++) {
        const float sx = i == 0 ? 1 : -1;
        s_rim[i][0] = bot[0] + sx * R * 0.92f * pl;
        s_rim[i][1] = bot[1] + 0.035f * pl;
        s_rim[i][2] = bot[2] - R * 0.35f * pl;
    }
}

void sheep_model_apply(const ch_pose_t *p)
{
    const float *v = p->v;
    /* the whole body: offset and squash/stretch on the root */
    if (s_joint[J_ROOT] >= 0) {
        r3d_bone_pose(s_joint[J_ROOT], v[CH_R(J_ROOT, 0)], v[CH_R(J_ROOT, 1)], v[CH_R(J_ROOT, 2)], v[CH_SX], v[CH_SY], v[CH_SZ]);
        r3d_bone_translate(s_joint[J_ROOT], v[CH_TX], v[CH_TY], v[CH_TZ]);
    }
    for (int j = J_PELVIS; j < J_COUNT; j++) pose_joint(j, p, 1, 1, 1);
    cake_place(v);                                       /* where the plate is; its rim = the palms' targets */
    arms_fix(p, 1.0f / 30);

    /* face: the pictures the character picked (character.c face(), expressions in character/expr.c) */
    int eye = (int)v[CH_EYE_PIC], brow = (int)v[CH_BROW_PIC], mouth = (int)v[CH_MOUTH_PIC];
    set_face(eye < 0 ? FACE_EYE_DOT : eye, brow < 0 ? FACE_BROW_NORMAL : brow, mouth < 0 ? FACE_MOUTH_CLOSED : mouth);

    /* brows: angle (+ = inner end down = angry) and height */
    for (int i = 0; i < 2; i++) {
        if (s_brow[i] < 0) continue;
        float a = v[i == 0 ? CH_BROW_R : CH_BROW_L];          /* brow 0 is at -x: his right */
        float up = 0.02f * v[CH_BROW_UP] - 0.006f * (a > 0 ? a : 0);
        float rz = (i == 0 ? 1 : -1) * 0.5f * a;                /* inner ends meet in the middle */
        r3d_bone_pose(s_brow[i], 0, 0, rz, 1, 1 + 0.4f * v[CH_BROW_UP], 1);
        r3d_bone_translate(s_brow[i], 0, up, 0);
    }
    scaled(s_bubble, v[CH_BUBBLE]);
    scaled(s_tear[0], v[CH_TEAR]);
    scaled(s_tear[1], v[CH_TEAR]);
    scaled(s_sweat, v[CH_SWEAT]);
    if (s_drool >= 0) {
        float d = v[CH_DROOL];
        if (d < 0.02f) r3d_bone_pose(s_drool, 0, 0, 0, 0.001f, 0.001f, 0.001f);
        else { r3d_bone_pose(s_drool, 0, 0, 0, 0.8f, 1.0f + 1.5f * d, 0.8f); r3d_bone_translate(s_drool, 0, -0.03f * d, 0); }
    }
}

void sheep_model_camera(float user_yaw, float t, r3d_camera_t *cam)
{
    cam->yaw = PI + user_yaw + 0.20f * sinf(TWO_PI * t / 13.0f);   /* the model faces +z: turn it to us */
    cam->pitch = 0.10f;
    cam->target[0] = 0;
    cam->target[1] = (SHEEP_MDL_MIN_Y + SHEEP_MDL_MAX_Y) * 0.5f;
    cam->target[2] = 0;
    cam->dist = 5.0f;
    cam->focal = SHEEP_SIZE * 200.0f * cam->dist / (SHEEP_MDL_MAX_Y - SHEEP_MDL_MIN_Y);   /* ~170 px tall */
    cam->outline_px = 0;
}

int sheep_model_tris(void) { return r3d_tri_count(); }
