#include "sheep_model.h"

#include <math.h>
#include <string.h>

#include "r3d_port.h"
#include "model_data.h"

/* Rotations are about the joint, in model axes: x = nod (+ forward, the model faces +z), y = turn, z = tilt
 * (+ raises the left arm, which is at +x). */
#define MB(name) (s_bone0 + SHEEP_MDL_B_##name)

static int       s_bone0 = 0;
static int       s_joint[J_COUNT];                  /* r3d bone per logical joint, -1 = the model has none */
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

void sheep_model_force_face(int eye, int brow, int mouth)
{
    s_force[0] = eye; s_force[1] = brow; s_force[2] = mouth;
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
    r3d_mesh(sheep_mdl_pos, sheep_mdl_nrm, sheep_mdl_uv, sheep_mdl_skin, SHEEP_MDL_VERTS,
             sheep_mdl_tri, SHEEP_MDL_TRIS, s_bone0, s_tex ? s_tex : sheep_mdl_texture, tl, false);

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
    /* wool plugs in the sleeves: with the arm out, you would see into the open sleeve */
    {
        const int wool = r3d_material(0xF2F1F4, true);
        for (int i = 0; i < 2; i++) {
            const int s = i == 0 ? -1 : 1;
            const float c[3] = { s * 0.285f, 0.46f, 0.085f }, r[3] = { 0.07f, 0.10f, 0.085f };
            r3d_ellipsoid(MB(CHEST), wool, c, r, NULL, 6, 10, -90, false);
        }
    }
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

void sheep_model_apply(const ch_pose_t *p)
{
    const float *v = p->v;
    /* the whole body: offset and squash/stretch on the root */
    if (s_joint[J_ROOT] >= 0) {
        r3d_bone_pose(s_joint[J_ROOT], v[CH_R(J_ROOT, 0)], v[CH_R(J_ROOT, 1)], v[CH_R(J_ROOT, 2)], v[CH_SX], v[CH_SY], v[CH_SZ]);
        r3d_bone_translate(s_joint[J_ROOT], v[CH_TX], v[CH_TY], v[CH_TZ]);
    }
    for (int j = J_PELVIS; j < J_COUNT; j++) pose_joint(j, p, 1, 1, 1);

    /* face: pick the nearest picture the model has. Like the cartoon, his eyes are small black dots;
       the big white eyes only come for strong moments (startled, scared, food, very excited). */
    float lid = 0.5f * (v[CH_LID_L] + v[CH_LID_R]);
    int eye;
    if (lid > 0.85f) eye = 2;
    else if (v[CH_SMILE] > 0.6f && lid > 0.45f) eye = 3;
    else if (lid > 0.45f) eye = 1;
    else eye = SHEEP_MDL_EYE_VARIANTS > 4 ? 4 : 0;
    if (v[CH_WIDE] > 0.3f && lid < 0.7f) eye = 0;

    int kind = (int)v[CH_MOUTH_KIND];
    float open = v[CH_MOUTH];
    int mouth;
    if (open < 0.12f) mouth = v[CH_SMILE] > 0.75f ? 4 : 0;
    else if (kind == VIS_O || kind == VIS_U) mouth = 3;
    else if (kind == VIS_LAUGH || open > 0.6f) mouth = (v[CH_SMILE] > 0.5f && open < 0.85f) ? 4 : 2;
    else mouth = (v[CH_SMILE] > 0.5f) ? 4 : 1;
    set_face(eye, 0, mouth);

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
