#!/usr/bin/env python3
"""
The grass cake (青草蛋糕) for the board: a GLB (models/dangao.glb, made with Meshy) -> src/cake_data.c/.h.

    venv/bin/python scripts/cake_to_model.py models/dangao.glb      (defaults: 1200 triangles, 0.38 wide, 0.8 high)

- Colours: each vertex takes its colour from the GLB's base-colour texture; after simplifying, each
  triangle gets one flat cartoon colour from a small palette (k-means: plate, cake, grass), so the board
  needs no texture for it.
- Size: the plate (or the cake) is --width model units wide, the bottom at y = 0, centred on x / z.
- Bites: three bite shapes (spheres) on the top front edge. Each cake triangle gets the bite at which it
  disappears (1, 2, 3). The plate is a separate mesh (plate_*): it stays in his hands while he eats.
"""
import argparse, io, os, struct, sys

import numpy as np

sys.path.insert(0, os.path.dirname(__file__))
from glb_to_model import load_glb          # noqa: E402


def base_color_image(j, view):
    from PIL import Image
    mat = j['materials'][0]
    tex = mat['pbrMetallicRoughness']['baseColorTexture']['index']
    img = j['images'][j['textures'][tex]['source']]
    return np.asarray(Image.open(io.BytesIO(view(img['bufferView']))).convert('RGB'), np.float64) / 255


def kmeans(x, k, iters=30):
    order = np.argsort(x.sum(1))
    c = x[order[np.linspace(0, len(x) - 1, k).astype(int)]].copy()     # start: dark .. light
    for _ in range(iters):
        lab = ((x[:, None, :] - c[None]) ** 2).sum(2).argmin(1)
        for i in range(k):
            if (lab == i).any():
                c[i] = x[lab == i].mean(0)
    return c, lab


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('glb')
    ap.add_argument('--tris', type=int, default=1200)
    ap.add_argument('--width', type=float, default=0.38, help='his arms are short: the plate rim at his palms (x +-0.2)')
    ap.add_argument('--yscale', type=float, default=0.8, help='a bit flatter: held at his chest it must not hide his mouth')
    ap.add_argument('--colors', type=int, default=3)
    ap.add_argument('--bright', type=float, default=1.35, help='brighter colours (the lit material darkens them)')
    ap.add_argument('--no-plate', action='store_true', help='leave the white plate out (he holds the cake itself)')
    ap.add_argument('--out', default='src/cake_data')
    a = ap.parse_args()
    import pymeshlab as ml

    j, view, acc = load_glb(a.glb)
    prim = j['meshes'][0]['primitives'][0]
    P = acc(prim['attributes']['POSITION']).astype(np.float64)
    UV = acc(prim['attributes']['TEXCOORD_0']).astype(np.float64)
    F = acc(prim['indices']).reshape(-1, 3).astype(np.int32)
    img = base_color_image(j, view)
    h, w = img.shape[:2]
    px = np.clip((UV[:, 0] % 1) * (w - 1), 0, w - 1).astype(int)
    py = np.clip((UV[:, 1] % 1) * (h - 1), 0, h - 1).astype(int)
    C = img[py, px]
    print(f'input: {len(P)} vertices, {len(F)} triangles')

    ms = ml.MeshSet()
    ms.add_mesh(ml.Mesh(vertex_matrix=P, face_matrix=F, v_color_matrix=np.c_[C, np.ones(len(C))]))
    ms.meshing_merge_close_vertices(threshold=ml.PercentageValue(0.1))
    ms.meshing_decimation_quadric_edge_collapse(targetfacenum=a.tris, preservenormal=True, preserveboundary=True,
                                                planarquadric=True, qualitythr=0.4)
    m = ms.current_mesh()
    P, F, C = m.vertex_matrix(), m.face_matrix(), m.vertex_color_matrix()[:, :3]
    print(f'simplified: {len(P)} vertices, {len(F)} triangles')

    # flat cartoon colours per triangle
    fc = C[F].mean(1)
    pal, lab = kmeans(fc, a.colors)
    light = pal.sum(1)
    plate = int(light.argmax()) if light.max() > 2.2 else -1            # white: the plate
    print('palette:', ['#%02X%02X%02X' % tuple((c * 255).astype(int)) for c in pal], 'plate:', plate)
    if a.no_plate and plate >= 0:
        keep = lab != plate
        F, lab = F[keep], lab[keep]
        used = np.unique(F)
        remap = -np.ones(len(P), int); remap[used] = np.arange(len(used))
        P, F = P[used], remap[F]
        plate = -1

    # size and place: bottom at 0, centred, --width wide
    P = P - [(P[:, 0].max() + P[:, 0].min()) / 2, P[:, 1].min(), (P[:, 2].max() + P[:, 2].min()) / 2]
    P *= a.width / max(np.ptp(P[:, 0]), np.ptp(P[:, 2]))
    P[:, 1] *= a.yscale
    Hgt = P[:, 1].max()

    # normals (smooth, per vertex)
    fn = np.cross(P[F[:, 1]] - P[F[:, 0]], P[F[:, 2]] - P[F[:, 0]])
    N = np.zeros_like(P)
    for k in range(3):
        np.add.at(N, F[:, k], fn)
    N /= np.linalg.norm(N, axis=1, keepdims=True) + 1e-12

    # bites: spheres on the top, on the side towards his mouth; a triangle goes at the first bite that holds it
    W = a.width
    # (on the top front edge, +z: the side the child sees; cartoons show the bite there)
    bites = [((-0.13 * W, 1.00 * Hgt, 0.16 * W), 0.36 * W),
             ((0.15 * W, 0.88 * Hgt, 0.14 * W), 0.40 * W),
             ((0.0, 0.55 * Hgt, 0.0), 0.75 * W)]
    cen = P[F].mean(1)
    gone = np.zeros(len(F), np.uint8)
    cake = lab != plate
    for i, (c, r) in reversed(list(enumerate(bites))):
        inside = (np.linalg.norm(cen - c, axis=1) < r) & cake
        gone[inside] = i + 1
    gone[cake & (gone == 0)] = 3                                       # the last bite takes the rest
    print('triangles gone at bite 1/2/3:', [(gone == b).sum() for b in (1, 2, 3)], 'plate:', (~cake).sum())

    pal = np.clip(pal * a.bright, 0, 1)
    def rgb(c): return '0x%02X%02X%02X' % tuple(np.clip(c * 255, 0, 255).astype(int))
    sponge = np.array([0.96, 0.86, 0.55])                              # inside of a bite

    def sub(mask):
        """The triangles in mask as their own mesh (own vertices)."""
        Fm = F[mask]; used = np.unique(Fm)
        remap = -np.ones(len(P), int); remap[used] = np.arange(len(used))
        return P[used], N[used], remap[Fm], lab[mask], gone[mask]
    parts = [('cake', sub(cake)), ('plate', sub(~cake))]
    with open(a.out + '.h', 'w') as f:
        f.write('#pragma once\n/* Generated by scripts/cake_to_model.py from %s - do not edit. */\n#include <stdint.h>\n\n' % os.path.basename(a.glb))
        f.write(f'#define CAKE_NCOL {len(pal)}\n#define CAKE_HEIGHT {Hgt:.4f}f   /* plate bottom (0) to the top */\n')
        f.write('#define CAKE_INSIDE ' + rgb(sponge) + '   /* the sponge seen in a bite */\n')
        f.write('extern const uint32_t cake_palette[CAKE_NCOL];\n\n')
        for name, (Pp, Np, Fp, Lp, Gp) in parts:
            U = name.upper()
            f.write(f'#define {U}_NV {len(Pp)}\n#define {U}_NT {len(Fp)}\n')
            if len(Fp):
                f.write(f'extern const float {name}_pos[{U}_NV][3];\nextern const int8_t {name}_nrm[{U}_NV][3];\n')
                f.write(f'extern const uint16_t {name}_tri[{U}_NT][3];\nextern const uint8_t {name}_col[{U}_NT];   /* index into cake_palette */\n')
                if name == 'cake':
                    f.write('extern const uint8_t cake_gone[CAKE_NT];   /* the bite (1-3) at which it is eaten */\n')
            f.write('\n')
    with open(a.out + '.c', 'w') as f:
        f.write('/* Generated by scripts/cake_to_model.py - do not edit. */\n#include "cake_data.h"\n\n')
        f.write('const uint32_t cake_palette[CAKE_NCOL] = {' + ','.join(rgb(c) for c in pal) + '};\n')
        for name, (Pp, Np, Fp, Lp, Gp) in parts:
            if not len(Fp):
                continue
            U = name.upper()
            f.write(f'const float {name}_pos[{U}_NV][3] = {{\n' + ',\n'.join('{%.4ff,%.4ff,%.4ff}' % tuple(p) for p in Pp) + '};\n')
            f.write(f'const int8_t {name}_nrm[{U}_NV][3] = {{\n' + ',\n'.join('{%d,%d,%d}' % tuple(np.round(n * 127).astype(int)) for n in Np) + '};\n')
            f.write(f'const uint16_t {name}_tri[{U}_NT][3] = {{\n' + ',\n'.join('{%d,%d,%d}' % tuple(t) for t in Fp) + '};\n')
            f.write(f'const uint8_t {name}_col[{U}_NT] = {{' + ','.join(str(int(x)) for x in Lp) + '};\n')
            if name == 'cake':
                f.write('const uint8_t cake_gone[CAKE_NT] = {' + ','.join(str(int(x)) for x in Gp) + '};\n')
    print(f'wrote {a.out}.c/.h: height {Hgt:.3f}, width {W}')


if __name__ == '__main__':
    main()
