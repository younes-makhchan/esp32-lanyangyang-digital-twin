#include "render3d.h"

#include "r3d_port.h"
#include <string.h>

#ifndef min
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#endif

#define MAX_BONES  64
#define MAX_MATS   24
#define RAMP_N     32
#define SHADE_N    64               /* light levels for textured triangles */
#define SUB        4                /* sub-pixel bits */
#define Z_SCALE    16777216.0f      /* 1/z * 2^24, stored >> Z_SHIFT in the 16-bit z-buffer */
#define Z_SHIFT    7
#define MAT_TEX    0xFF             /* tri_t.mat value: textured triangle */

typedef struct { float m[3][3]; float t[3]; } xf_t;

typedef struct {
    int   parent;
    float pivot[3];                 /* model space, rest pose */
    float rx, ry, rz, sx, sy, sz;   /* this frame's pose */
    float tx, ty, tz;               /* this frame's offset from the rest position (parent space) */
    xf_t  world;                    /* model (rest) -> posed model */
} bone_t;

/* Model-space vertex, skinned to up to two bones (b0 with weight w/255, b1 with the rest). */
typedef struct { float p[3]; float n[3]; uint16_t u, v; uint8_t b0, b1, w; } mvert_t;
typedef struct { uint16_t a, b, c; uint8_t mat; uint8_t outline; uint8_t inside; } tri_t;   /* inside: material of the back face, NO_INSIDE = not drawn */
#define NO_INSIDE 0xFF
#define TRI_HIDDEN 0x80             /* in tri_t.outline: the triangle is not drawn (a bite taken out of the cake) */
typedef struct { float x, y; int32_t z, i, u, v; float vx, vy, vz; } sv_t;   /* screen vertex + view position */

static int s_w, s_h;
static mvert_t *s_mv;
static tri_t   *s_tri;
static sv_t    *s_sv, *s_ov;        /* the vertex, and its outline (pushed out) copy */
static int s_nv, s_nt, s_maxv, s_maxt;

static bone_t   s_bones[MAX_BONES];
static int      s_nbones;
static uint16_t s_ramp[MAX_MATS][RAMP_N];
static int      s_nmats;
static uint16_t s_outline_ramp[RAMP_N];
static float    s_outline_px;
static r3d_box_t s_box;           /* this frame's screen box (r3d_transform) */
static uint16_t s_edge_col = 0;   /* ink line colour (RGB565), 0 = no ink lines */
static uint16_t s_shade[3][SHADE_N];   /* light level -> multiplier per channel (r, g, b), 256 = 1.0 */

static const uint16_t *s_tex = NULL;
static int s_tex_log2 = 8;

/* Direction towards the light, in view space (camera looks down +z, y up): from the upper left, in front. */
static const float LIGHT[3] = { -0.45f, 0.65f, -0.62f };

/* ------------------------------------------------------------------ maths */

static inline uint16_t rgb565(int r, int g, int b)
{
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static void rot_xyz(float rx, float ry, float rz, float out[3][3])
{
    /* R = Ry * Rx * Rz */
    float cx = cosf(rx), sx = sinf(rx), cy = cosf(ry), sy = sinf(ry), cz = cosf(rz), sz = sinf(rz);
    const float Rz[3][3] = { { cz, -sz, 0 }, { sz, cz, 0 }, { 0, 0, 1 } };
    const float Rx[3][3] = { { 1, 0, 0 }, { 0, cx, -sx }, { 0, sx, cx } };
    const float Ry[3][3] = { { cy, 0, sy }, { 0, 1, 0 }, { -sy, 0, cy } };
    float t[3][3];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) t[i][j] = Rx[i][0] * Rz[0][j] + Rx[i][1] * Rz[1][j] + Rx[i][2] * Rz[2][j];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) out[i][j] = Ry[i][0] * t[0][j] + Ry[i][1] * t[1][j] + Ry[i][2] * t[2][j];
}

static void xf_mul(const xf_t *a, const xf_t *b, xf_t *o)        /* o = a * b */
{
    xf_t r;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) r.m[i][j] = a->m[i][0] * b->m[0][j] + a->m[i][1] * b->m[1][j] + a->m[i][2] * b->m[2][j];
        r.t[i] = a->m[i][0] * b->t[0] + a->m[i][1] * b->t[1] + a->m[i][2] * b->t[2] + a->t[i];
    }
    *o = r;
}

/* --------------------------------------------------------------- building */

bool r3d_init(int max_verts, int max_tris, int screen_w, int screen_h)
{
    s_w = screen_w;
    s_h = screen_h;
    s_maxv = max_verts;
    s_maxt = max_tris;
    s_mv  = (mvert_t *)R3D_ALLOC(sizeof(mvert_t) * max_verts);
    s_tri = (tri_t *)R3D_ALLOC(sizeof(tri_t) * max_tris);
    s_sv  = (sv_t *)R3D_ALLOC(sizeof(sv_t) * max_verts);
    s_ov  = (sv_t *)R3D_ALLOC(sizeof(sv_t) * max_verts);
    s_nv = s_nt = s_nbones = s_nmats = 0;
    r3d_outline_color(0x2A1D17);

    r3d_toon(true);
    return s_mv && s_tri && s_sv && s_ov;
}

int r3d_bone(int parent, float x, float y, float z)
{
    if (s_nbones >= MAX_BONES) return 0;
    bone_t &b = s_bones[s_nbones];
    b.parent = parent;
    b.pivot[0] = x; b.pivot[1] = y; b.pivot[2] = z;
    b.rx = b.ry = b.rz = 0;
    b.sx = b.sy = b.sz = 1;
    b.tx = b.ty = b.tz = 0;
    return s_nbones++;
}

void r3d_bone_pose(int bone, float rx, float ry, float rz, float sx, float sy, float sz)
{
    if (bone < 0 || bone >= s_nbones) return;
    bone_t &b = s_bones[bone];
    b.rx = rx; b.ry = ry; b.rz = rz;
    b.sx = sx; b.sy = sy; b.sz = sz;
}

void r3d_bone_translate(int bone, float tx, float ty, float tz)
{
    if (bone < 0 || bone >= s_nbones) return;
    bone_t &b = s_bones[bone];
    b.tx = tx; b.ty = ty; b.tz = tz;
}

int r3d_bone_count(void) { return s_nbones; }

void r3d_bone_apply(int bone, const float p[3], float out[3])
{
    if (bone < 0 || bone >= s_nbones) { out[0] = p[0]; out[1] = p[1]; out[2] = p[2]; return; }
    const bone_t &B = s_bones[bone];            /* posed = world * (p - pivot), as the skinning does */
    const float q[3] = { p[0] - B.pivot[0], p[1] - B.pivot[1], p[2] - B.pivot[2] };
    for (int i = 0; i < 3; i++) out[i] = B.world.m[i][0] * q[0] + B.world.m[i][1] * q[1] + B.world.m[i][2] * q[2] + B.world.t[i];
}

/** Cartoon ramp: shadow / mid / light bands with a short blend between them. */
static void make_ramp(uint32_t rgb, bool lit, uint16_t *ramp)
{
    int R = (rgb >> 16) & 0xFF, G = (rgb >> 8) & 0xFF, B = rgb & 0xFF;
    for (int k = 0; k < RAMP_N; k++) {
        float t = (k + 0.5f) / RAMP_N, f;
        if (!lit)            f = 1.0f;
        else if (t < 0.36f)  f = 0.62f;
        else if (t < 0.44f)  f = 0.62f + (t - 0.36f) / 0.08f * (0.86f - 0.62f);
        else if (t < 0.70f)  f = 0.86f;
        else if (t < 0.76f)  f = 0.86f + (t - 0.70f) / 0.06f * (1.0f - 0.86f);
        else                 f = 1.0f;
        /* shadows lean a little towards blue-violet, like painted cartoons */
        float cool = lit ? (1.0f - f) * 0.35f : 0.0f;
        ramp[k] = rgb565((int)(R * f * (1 - cool)), (int)(G * f * (1 - cool * 0.6f)), (int)(B * f + 40 * cool));
    }
}

int r3d_material(uint32_t rgb, bool lit)
{
    if (s_nmats >= MAX_MATS) return 0;
    make_ramp(rgb, lit, s_ramp[s_nmats]);
    return s_nmats++;
}

void r3d_outline_color(uint32_t rgb)
{
    make_ramp(rgb, false, s_outline_ramp);
}

void r3d_ellipsoid(int bone, int mat, const float c[3], const float r[3], const float *rot_deg,
                   int lat, int lon, float lat_from_deg, bool outline)
{
    int nv = (lat + 1) * lon;
    if (s_nv + nv > s_maxv || s_nt + lat * lon * 2 > s_maxt || bone >= s_nbones) {
        R3D_LOG("[r3d] scene full, part skipped (%d verts, %d tris)\n", s_nv, s_nt);
        return;
    }
    float R[3][3];
    rot_xyz(rot_deg ? rot_deg[0] * DEG_TO_RAD : 0, rot_deg ? rot_deg[1] * DEG_TO_RAD : 0,
            rot_deg ? rot_deg[2] * DEG_TO_RAD : 0, R);
    const float lat0 = lat_from_deg * DEG_TO_RAD;

    int base = s_nv;
    for (int i = 0; i <= lat; i++) {
        float phi = lat0 + (HALF_PI - lat0) * i / lat;
        for (int j = 0; j < lon; j++) {
            float th = TWO_PI * j / lon;
            float u[3] = { cosf(phi) * cosf(th), sinf(phi), cosf(phi) * sinf(th) };
            float p[3] = { r[0] * u[0], r[1] * u[1], r[2] * u[2] };
            float n[3] = { u[0] / r[0], u[1] / r[1], u[2] / r[2] };
            mvert_t &v = s_mv[s_nv++];
            float len = 0;
            for (int k = 0; k < 3; k++) {
                v.p[k] = R[k][0] * p[0] + R[k][1] * p[1] + R[k][2] * p[2] + c[k];
                v.n[k] = R[k][0] * n[0] + R[k][1] * n[1] + R[k][2] * n[2];
                len += v.n[k] * v.n[k];
            }
            len = 1.0f / sqrtf(len);
            for (int k = 0; k < 3; k++) v.n[k] *= len;
            v.b0 = v.b1 = (uint8_t)bone;
            v.w = 255;
            v.u = v.v = 0;
        }
    }

    for (int i = 0; i < lat; i++) {
        for (int j = 0; j < lon; j++) {
            int a = base + i * lon + j, b = base + i * lon + (j + 1) % lon;
            int c2 = a + lon, d = b + lon;
            int q[2][3] = { { a, b, d }, { a, d, c2 } };
            for (int k = 0; k < 2; k++) {
                const float *A = s_mv[q[k][0]].p, *B = s_mv[q[k][1]].p, *C = s_mv[q[k][2]].p;
                float e1[3] = { B[0] - A[0], B[1] - A[1], B[2] - A[2] }, e2[3] = { C[0] - A[0], C[1] - A[1], C[2] - A[2] };
                float g[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0] };
                float gl = g[0] * g[0] + g[1] * g[1] + g[2] * g[2];
                if (gl < 1e-12f) continue;                     /* collapsed at a pole */
                float nsum = 0;
                for (int m = 0; m < 3; m++)
                    nsum += g[m] * (s_mv[q[k][0]].n[m] + s_mv[q[k][1]].n[m] + s_mv[q[k][2]].n[m]);
                tri_t &t = s_tri[s_nt++];
                t.a = (uint16_t)q[k][0];
                t.mat = (uint8_t)mat;
                t.outline = outline;
                t.inside = NO_INSIDE;
                if (nsum >= 0) { t.b = (uint16_t)q[k][1]; t.c = (uint16_t)q[k][2]; }   /* winding = outward normal */
                else           { t.b = (uint16_t)q[k][2]; t.c = (uint16_t)q[k][1]; }
            }
        }
    }
}

bool r3d_mesh(const float (*pos)[3], const int8_t (*nrm)[3], const uint16_t (*uv)[2], const uint8_t (*skin)[3],
              int nv, const uint16_t (*tri)[3], int nt, int bone_base,
              const uint16_t *tex, int tex_log2, bool outline)
{
    if (s_nv + nv > s_maxv || s_nt + nt > s_maxt) {
        R3D_LOG("[r3d] mesh does not fit (%d+%d verts, %d+%d tris)\n", s_nv, nv, s_nt, nt);
        return false;
    }
    s_tex = tex;
    s_tex_log2 = tex_log2;
    int base = s_nv;
    for (int i = 0; i < nv; i++) {
        mvert_t &v = s_mv[s_nv++];
        for (int k = 0; k < 3; k++) {
            v.p[k] = pos[i][k];
            v.n[k] = nrm[i][k] / 127.0f;
        }
        v.u = uv[i][0];
        v.v = uv[i][1];
        v.b0 = (uint8_t)(bone_base + skin[i][0]);
        v.b1 = (uint8_t)(bone_base + skin[i][1]);
        v.w = skin[i][2];
    }
    for (int t = 0; t < nt; t++) {
        tri_t &T = s_tri[s_nt++];
        T.a = (uint16_t)(base + tri[t][0]);
        T.b = (uint16_t)(base + tri[t][1]);
        T.c = (uint16_t)(base + tri[t][2]);
        T.mat = MAT_TEX;
        T.outline = outline;
        T.inside = NO_INSIDE;
    }
    return true;
}

int r3d_flat_mesh(int bone, const float (*pos)[3], const int8_t (*nrm)[3], int nv,
                  const uint16_t (*tri)[3], int nt, const uint8_t *col, const int *mats, bool outline)
{
    if (s_nv + nv > s_maxv || s_nt + nt > s_maxt) {
        R3D_LOG("[r3d] flat mesh does not fit (%d+%d verts, %d+%d tris)\n", s_nv, nv, s_nt, nt);
        return -1;
    }
    const int base = s_nv, first = s_nt;
    for (int i = 0; i < nv; i++) {
        mvert_t &v = s_mv[s_nv++];
        for (int k = 0; k < 3; k++) { v.p[k] = pos[i][k]; v.n[k] = nrm[i][k] / 127.0f; }
        v.u = v.v = 0;
        v.b0 = v.b1 = (uint8_t)bone;
        v.w = 255;
    }
    for (int t = 0; t < nt; t++) {
        tri_t &T = s_tri[s_nt++];
        T.a = (uint16_t)(base + tri[t][0]);
        T.b = (uint16_t)(base + tri[t][1]);
        T.c = (uint16_t)(base + tri[t][2]);
        T.mat = (uint8_t)mats[col[t]];
        T.outline = outline;
        T.inside = NO_INSIDE;
    }
    return first;
}

void r3d_tri_hide(int t, bool hidden)
{
    if (t < 0 || t >= s_nt) return;
    if (hidden) s_tri[t].outline |= TRI_HIDDEN; else s_tri[t].outline &= (uint8_t)~TRI_HIDDEN;
}

void r3d_tri_inside(int t, int mat)
{
    if (t < 0 || t >= s_nt) return;
    if (mat < 0) s_tri[t].inside = NO_INSIDE;                  /* -1: the back face is not drawn again */
    else if (mat < s_nmats) s_tri[t].inside = (uint8_t)mat;
}

void r3d_toon(bool on)
{
    for (int k = 0; k < SHADE_N; k++) {
        float t = (k + 0.5f) / SHADE_N, f, r, g, b;
        if (!on) {                       /* the old smooth light */
            f = 0.58f + 0.52f * powf(t, 1.4f);
            r = g = b = f;
        } else {
            /* the soft light that gives the wool its puffy volume (hard cel bands flattened it), with
             * the painted cartoon's colour: shadows lean cool blue-grey, the light stays neutral, so
             * his wool stays white */
            f = 0.58f + 0.52f * powf(t, 1.4f);
            const float cool = t < 0.6f ? (0.6f - t) / 0.6f : 0;
            r = f * (1 - 0.05f * cool);
            g = f * (1 - 0.02f * cool);
            b = f * (1 + 0.06f * cool);
        }
        s_shade[0][k] = (uint16_t)(256.0f * r);
        s_shade[1][k] = (uint16_t)(256.0f * g);
        s_shade[2][k] = (uint16_t)(256.0f * b);
    }
}

int r3d_vert_count(void) { return s_nv; }
int r3d_tri_count(void)  { return s_nt; }

/* -------------------------------------------------------------- transform */

static void project(float vx, float vy, float vz, float focal, sv_t *o, r3d_box_t *box)
{
    if (vz < 0.05f) vz = 0.05f;
    float inv = 1.0f / vz;
    o->vx = vx; o->vy = vy; o->vz = vz;
    o->x = s_w * 0.5f + vx * focal * inv;
    o->y = s_h * 0.5f - vy * focal * inv;
    o->z = (int32_t)(inv * Z_SCALE);
    int ix = (int)o->x, iy = (int)o->y;
    if (ix < box->x1) box->x1 = ix;
    if (ix > box->x2) box->x2 = ix;
    if (iy < box->y1) box->y1 = iy;
    if (iy > box->y2) box->y2 = iy;
}

void r3d_bones_update(void)
{
    /* bones: world = parent * T(pivot - parent pivot) * R * S */
    for (int b = 0; b < s_nbones; b++) {
        bone_t &B = s_bones[b];
        xf_t local;
        float R[3][3];
        rot_xyz(B.rx, B.ry, B.rz, R);
        const float s[3] = { B.sx, B.sy, B.sz };
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) local.m[i][j] = R[i][j] * s[j];
        const float *pp = B.parent >= 0 ? s_bones[B.parent].pivot : NULL;
        const float off[3] = { B.tx, B.ty, B.tz };
        for (int i = 0; i < 3; i++) local.t[i] = B.pivot[i] - (pp ? pp[i] : 0) + off[i];
        if (B.parent >= 0) xf_mul(&s_bones[B.parent].world, &local, &B.world);
        else               B.world = local;
    }
}

void r3d_bones_update_range(int first, int last)
{
    for (int b = first; b <= last && b < s_nbones; b++) {
        if (b < 0) continue;
        bone_t &B = s_bones[b];
        xf_t local;
        float R[3][3];
        rot_xyz(B.rx, B.ry, B.rz, R);
        const float s[3] = { B.sx, B.sy, B.sz };
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) local.m[i][j] = R[i][j] * s[j];
        const float *pp = B.parent >= 0 ? s_bones[B.parent].pivot : NULL;
        const float off[3] = { B.tx, B.ty, B.tz };
        for (int i = 0; i < 3; i++) local.t[i] = B.pivot[i] - (pp ? pp[i] : 0) + off[i];
        if (B.parent >= 0) xf_mul(&s_bones[B.parent].world, &local, &B.world);
        else               B.world = local;
    }
}

void r3d_transform(const r3d_camera_t *cam, r3d_box_t *box)
{
    r3d_bones_update();

    /* camera: V = T(0,0,dist) * Rx(pitch) * Ry(yaw) * T(-target) */
    xf_t view;
    rot_xyz(cam->pitch, 0, 0, view.m);
    {
        float Ry[3][3], t[3][3];
        rot_xyz(0, cam->yaw, 0, Ry);
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) t[i][j] = view.m[i][0] * Ry[0][j] + view.m[i][1] * Ry[1][j] + view.m[i][2] * Ry[2][j];
        memcpy(view.m, t, sizeof(t));
    }
    for (int i = 0; i < 3; i++)
        view.t[i] = -(view.m[i][0] * cam->target[0] + view.m[i][1] * cam->target[1] + view.m[i][2] * cam->target[2]);
    view.t[2] += cam->dist;

    /* per bone: model-space vertex -> view space = V * world * T(-pivot) */
    xf_t mv[MAX_BONES];
    for (int b = 0; b < s_nbones; b++) {
        xf_t to_local = { { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } },
                          { -s_bones[b].pivot[0], -s_bones[b].pivot[1], -s_bones[b].pivot[2] } };
        xf_t w;
        xf_mul(&s_bones[b].world, &to_local, &w);
        xf_mul(&view, &w, &mv[b]);
    }

    box->x1 = s_w; box->y1 = s_h; box->x2 = -1; box->y2 = -1;
    s_outline_px = cam->outline_px;
    const float out_k = cam->outline_px / cam->focal;     /* view units per pixel, per unit of depth */
    const int tex_shift = s_tex_log2;                     /* uv 0..65535 (16 bits) -> texel << 16: x size / 2^16 x 2^16 */

    for (int v = 0; v < s_nv; v++) {
        const mvert_t &M = s_mv[v];
        float p[3], n[3], len = 0;
        const xf_t &X = mv[M.b0];
        for (int k = 0; k < 3; k++) {
            p[k] = X.m[k][0] * M.p[0] + X.m[k][1] * M.p[1] + X.m[k][2] * M.p[2] + X.t[k];
            n[k] = X.m[k][0] * M.n[0] + X.m[k][1] * M.n[1] + X.m[k][2] * M.n[2];
        }
        if (M.w < 255 && M.b1 != M.b0) {                  /* blend with the second bone */
            const xf_t &Y = mv[M.b1];
            float wa = M.w / 255.0f, wb = 1.0f - wa;
            for (int k = 0; k < 3; k++) {
                float q = Y.m[k][0] * M.p[0] + Y.m[k][1] * M.p[1] + Y.m[k][2] * M.p[2] + Y.t[k];
                float m = Y.m[k][0] * M.n[0] + Y.m[k][1] * M.n[1] + Y.m[k][2] * M.n[2];
                p[k] = p[k] * wa + q * wb;
                n[k] = n[k] * wa + m * wb;
            }
        }
        len = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
        if (len < 1e-12f) { n[0] = 0; n[1] = 0; n[2] = -1; }
        else {
            len = 1.0f / sqrtf(len);
            n[0] *= len; n[1] *= len; n[2] *= len;
        }
        /* half-Lambert: soft wrap-around light */
        float t = 0.5f + 0.5f * (n[0] * LIGHT[0] + n[1] * LIGHT[1] + n[2] * LIGHT[2]);

        project(p[0], p[1], p[2], cam->focal, &s_sv[v], box);
        s_sv[v].i = (int32_t)(t * (float)(RAMP_N << 19));   /* ramp index = i >> 19 (shade index = i >> 18) */
        s_sv[v].u = (int32_t)M.u << tex_shift;
        s_sv[v].v = (int32_t)M.v << tex_shift;
        if (cam->outline_px > 0) {
            float k = out_k * p[2];                         /* constant thickness on screen */
            project(p[0] + n[0] * k, p[1] + n[1] * k, p[2] + n[2] * k, cam->focal, &s_ov[v], box);
            s_ov[v].i = s_ov[v].u = s_ov[v].v = 0;
        }
    }

    if (box->x2 >= box->x1) {
        box->x1 -= 2; box->y1 -= 2; box->x2 += 2; box->y2 += 2;
        if (box->x1 < 0) box->x1 = 0;
        if (box->y1 < 0) box->y1 = 0;
        if (box->x2 > s_w - 1) box->x2 = s_w - 1;
        if (box->y2 > s_h - 1) box->y2 = s_h - 1;
    }
    s_box = *box;
}

/* ----------------------------------------------------------------- raster */

static uint16_t *s_px, *s_zb;

/** Triangle with z-buffer. @p ramp != NULL: colour ramp by light; NULL: textured and lit. */
static void raster_tri(const sv_t *v0, const sv_t *v1, const sv_t *v2, const uint16_t *ramp)
{
    const float one = (float)(1 << SUB);
    int x0 = (int)lrintf(v0->x * one), y0 = (int)lrintf(v0->y * one);
    int x1 = (int)lrintf(v1->x * one), y1 = (int)lrintf(v1->y * one);
    int x2 = (int)lrintf(v2->x * one), y2 = (int)lrintf(v2->y * one);
    int area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if (area == 0) return;
    if (area < 0) {                                         /* positive winding for the edge test */
        const sv_t *t = v1; v1 = v2; v2 = t;
        int a = x1; x1 = x2; x2 = a;
        a = y1; y1 = y2; y2 = a;
    }

    int minx = min(x0, min(x1, x2)) >> SUB, maxx = (max(x0, max(x1, x2)) >> SUB) + 1;
    int miny = min(y0, min(y1, y2)) >> SUB, maxy = (max(y0, max(y1, y2)) >> SUB) + 1;
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx > s_w - 1) maxx = s_w - 1;
    if (maxy > s_h - 1) maxy = s_h - 1;
    if (minx > maxx || miny > maxy) return;

    /* attribute planes in pixels: A(x,y) = A0 + dAdx*(x-x0) + dAdy*(y-y0) */
    float fx0 = x0 / one, fy0 = y0 / one;
    float ex1 = x1 / one - fx0, ey1 = y1 / one - fy0, ex2 = x2 / one - fx0, ey2 = y2 / one - fy0;
    float D = ex1 * ey2 - ex2 * ey1;
    if (D <= 0) return;
    float invD = 1.0f / D;
    float sx = minx + 0.5f - fx0, sy = miny + 0.5f - fy0;
#define PLANE(F, row, stx, sty) \
    int32_t row, stx, sty; { \
        float d1 = (float)(v1->F - v0->F), d2 = (float)(v2->F - v0->F); \
        float gx = (d1 * ey2 - d2 * ey1) * invD, gy = (d2 * ex1 - d1 * ex2) * invD; \
        row = (int32_t)(v0->F + gx * sx + gy * sy); stx = (int32_t)lrintf(gx); sty = (int32_t)lrintf(gy); }
    PLANE(z, zrow, zstepx, zstepy)
    PLANE(i, irow, istepx, istepy)

    const int half = 1 << (SUB - 1);
    const int px0 = (minx << SUB) + half, py0 = (miny << SUB) + half;
    int e0 = (x1 - x0) * (py0 - y0) - (y1 - y0) * (px0 - x0);
    int e1 = (x2 - x1) * (py0 - y1) - (y2 - y1) * (px0 - x1);
    int e2 = (x0 - x2) * (py0 - y2) - (y0 - y2) * (px0 - x2);
    const int S = 1 << SUB;
    const int dx0 = -(y1 - y0) * S, dy0 = (x1 - x0) * S;
    const int dx1 = -(y2 - y1) * S, dy1 = (x2 - x1) * S;
    const int dx2 = -(y0 - y2) * S, dy2 = (x0 - x2) * S;

    if (ramp) {
        for (int y = miny; y <= maxy; y++) {
            int a = e0, b = e1, c = e2;
            int32_t z = zrow, in = irow;
            uint16_t *row = s_px + y * s_w, *zr = s_zb + y * s_w;
            bool inside = false;
            for (int x = minx; x <= maxx; x++) {
                if ((a | b | c) >= 0) {
                    inside = true;
                    int32_t zz = z >> Z_SHIFT;
                    if (zz > 65535) zz = 65535;
                    if (zz > (int32_t)zr[x]) {
                        zr[x] = (uint16_t)zz;
                        int k = in >> 19;
                        if (k < 0) k = 0;
                        else if (k >= RAMP_N) k = RAMP_N - 1;
                        row[x] = ramp[k];
                    }
                } else if (inside) {
                    break;                                  /* convex: nothing more on this row */
                }
                a += dx0; b += dx1; c += dx2;
                z += zstepx; in += istepx;
            }
            e0 += dy0; e1 += dy1; e2 += dy2;
            zrow += zstepy; irow += istepy;
        }
        return;
    }

    /* textured: affine u/v (the triangles are small on this screen), lit by the shade table */
    PLANE(u, urow, ustepx, ustepy)
    PLANE(v, vrow, vstepx, vstepy)
#undef PLANE
    const uint16_t *tex = s_tex;
    const int tl = s_tex_log2, tmask = (1 << tl) - 1;
    for (int y = miny; y <= maxy; y++) {
        int a = e0, b = e1, c = e2;
        int32_t z = zrow, in = irow, u = urow, v = vrow;
        uint16_t *row = s_px + y * s_w, *zr = s_zb + y * s_w;
        bool inside = false;
        for (int x = minx; x <= maxx; x++) {
            if ((a | b | c) >= 0) {
                inside = true;
                int32_t zz = z >> Z_SHIFT;
                if (zz > 65535) zz = 65535;
                if (zz > (int32_t)zr[x]) {
                    zr[x] = (uint16_t)zz;
                    /* clamp, never wrap: a pixel at a triangle's edge can land a hair outside its uv
                     * piece; wrapping sent it to the far side of the texture (a speck of a random colour) */
                    int tu = u >> 16, tv = v >> 16;
                    tu = tu < 0 ? 0 : (tu > tmask ? tmask : tu);
                    tv = tv < 0 ? 0 : (tv > tmask ? tmask : tv);
                    uint32_t t = tex[(tv << tl) | tu];
                    int k = in >> 18;
                    if (k < 0) k = 0;
                    else if (k >= SHADE_N) k = SHADE_N - 1;
                    uint32_t r = ((t >> 11) * s_shade[0][k]) >> 8, g = (((t >> 5) & 63) * s_shade[1][k]) >> 8,
                             bl = ((t & 31) * s_shade[2][k]) >> 8;
                    if (r > 31) r = 31;
                    if (g > 63) g = 63;
                    if (bl > 31) bl = 31;
                    row[x] = (uint16_t)((r << 11) | (g << 5) | bl);
                }
            } else if (inside) {
                break;
            }
            a += dx0; b += dx1; c += dx2;
            z += zstepx; in += istepx; u += ustepx; v += vstepx;
        }
        e0 += dy0; e1 += dy1; e2 += dy2;
        zrow += zstepy; irow += istepy; urow += ustepy; vrow += vstepy;
    }
}

static inline bool front_facing(const sv_t *a, const sv_t *b, const sv_t *c)
{
    /* view space: camera at the origin. Front when the outward normal points at the camera. */
    float e1x = b->vx - a->vx, e1y = b->vy - a->vy, e1z = b->vz - a->vz;
    float e2x = c->vx - a->vx, e2y = c->vy - a->vy, e2z = c->vz - a->vz;
    float nx = e1y * e2z - e1z * e2y, ny = e1z * e2x - e1x * e2z, nz = e1x * e2y - e1y * e2x;
    return nx * a->vx + ny * a->vy + nz * a->vz < 0;
}

void r3d_ink(uint32_t rgb, bool on)
{
    s_edge_col = on ? rgb565((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF) : 0;
}

/** Ink lines, like the cartoon's: a pixel whose neighbour (right, left, below, above) is clearly
 *  farther away, or the background, is on an edge (his silhouette, an arm over the body, the head over
 *  the body). One pass over the depth buffer in his box: much cheaper than an inverted hull. */
static void ink_edges(void)
{
    if (!s_edge_col || s_box.x2 < s_box.x1) return;
    const int x1 = s_box.x1, x2 = s_box.x2, y1 = s_box.y1, y2 = s_box.y2;
    for (int y = y1; y <= y2; y++) {
        const uint16_t *z = s_zb + y * s_w;
        uint16_t *row = s_px + y * s_w;
        for (int x = x1; x <= x2; x++) {
            const int zc = z[x];
            if (!zc) continue;
            const int far = zc - (zc >> 5) - 2;               /* 3 % farther: another surface behind */
            if ((x > 0 && z[x - 1] < far) || (x < s_w - 1 && z[x + 1] < far) ||
                (y > 0 && z[x - s_w] < far) || (y < s_h - 1 && z[x + s_w] < far))
                row[x] = s_edge_col;
        }
    }
}

void r3d_raster(uint16_t *px, uint16_t *zb)
{
    s_px = px;
    s_zb = zb;
    for (int t = 0; t < s_nt; t++) {
        const tri_t &T = s_tri[t];
        if (T.outline & TRI_HIDDEN) continue;
        const sv_t *a = &s_sv[T.a], *b = &s_sv[T.b], *c = &s_sv[T.c];
        if (front_facing(a, b, c)) raster_tri(a, b, c, T.mat == MAT_TEX ? NULL : s_ramp[T.mat]);
        else if (T.inside != NO_INSIDE) raster_tri(a, b, c, s_ramp[T.inside]);   /* seen through a hole */
        if ((T.outline & 1) && s_outline_px > 0) {
            const sv_t *oa = &s_ov[T.a], *ob = &s_ov[T.b], *oc = &s_ov[T.c];
            if (!front_facing(oa, ob, oc)) raster_tri(oa, ob, oc, s_outline_ramp);   /* inverted hull */
        }
    }
    ink_edges();
}
