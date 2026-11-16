#!/usr/bin/env python3
"""
Convert a rigged, textured character (.glb, e.g. from Meshy AI) into a compact C model for the board.

    venv/bin/pip install numpy pillow scipy pymeshlab
    venv/bin/python scripts/glb_to_model.py models/character.glb            # -> src/model_data.c / .h
    venv/bin/python scripts/glb_to_model.py models/character.glb --tris 6000 --tex 256

What it does
  1. Reads the first skinned mesh, its base-colour texture and its skeleton.
  2. Welds the vertices the exporter split along texture seams, then reduces the triangle count with
     MeshLab's texture-aware quadric decimation (texture seams stay where they are).
  3. Gives every new vertex the skin weights of the nearest original vertex, maps the weights onto a
     reduced skeleton (finger bones merged into the hand) and keeps the two strongest bones per vertex.
  4. Box-filters the texture down to N x N RGB565.
  5. Writes src/model_data.h + src/model_data.c (git-ignored: the model is personal, keep it out of git).

Bones are exported as pivots (joint positions in the bind pose) + parent; the board animates them by
rotating about those pivots, so rest rotations are not needed.
"""
import argparse
import io
import json
import os
import struct
import sys

import numpy as np
from PIL import Image


def load_glb(path):
    f = open(path, 'rb').read()
    magic, _, _ = struct.unpack('<III', f[:12])
    if magic != 0x46546C67:
        sys.exit('not a .glb file')
    jl = struct.unpack('<I', f[12:16])[0]
    j = json.loads(f[20:20 + jl])
    bin0 = 20 + jl + 8

    def view(i):
        v = j['bufferViews'][i]
        o = bin0 + v.get('byteOffset', 0)
        return f[o:o + v['byteLength']]

    def acc(i):
        a = j['accessors'][i]
        v = j['bufferViews'][a['bufferView']]
        dt = {5126: np.float32, 5123: np.uint16, 5125: np.uint32, 5121: np.uint8}[a['componentType']]
        n = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4, 'MAT4': 16}[a['type']]
        o = bin0 + v.get('byteOffset', 0) + a.get('byteOffset', 0)
        stride = v.get('byteStride', 0)
        item = np.dtype(dt).itemsize * n
        if stride and stride != item:
            raw = np.frombuffer(f, np.uint8, a['count'] * stride, o).reshape(a['count'], stride)[:, :item]
            out = np.frombuffer(raw.tobytes(), dt).reshape(a['count'], n)
        else:
            out = np.frombuffer(f, dt, a['count'] * n, o).reshape(a['count'], n)
        if a.get('normalized') and dt != np.float32:
            out = out.astype(np.float32) / np.iinfo(dt).max
        return out

    return j, view, acc


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('glb')
    ap.add_argument('--tris', type=int, default=8000, help='target triangle count')
    ap.add_argument('--tex', type=int, default=256, help='texture size (square, power of two)')
    ap.add_argument('--out', default='src/model_data', help='output path without extension')
    ap.add_argument('--name', default='Model')
    ap.add_argument('--face', help='face features JSON (eyes, nose, mouth): paints blink / mouth variants')
    args = ap.parse_args()

    import pymeshlab as ml
    from scipy.spatial import cKDTree

    j, view, acc = load_glb(args.glb)
    node_mesh = next(i for i, n in enumerate(j['nodes']) if 'mesh' in n and 'skin' in n)
    prim = j['meshes'][j['nodes'][node_mesh]['mesh']]['primitives'][0]
    at = prim['attributes']
    P = acc(at['POSITION']).astype(np.float64)
    UV = acc(at['TEXCOORD_0']).astype(np.float64)
    JN = acc(at['JOINTS_0']).astype(np.int32)
    WT = acc(at['WEIGHTS_0']).astype(np.float64)
    F = acc(prim['indices']).reshape(-1, 3).astype(np.int32)
    print(f'input: {len(P)} vertices, {len(F)} triangles')

    # --- skeleton --------------------------------------------------------------------------------
    skin = j['skins'][j['nodes'][node_mesh]['skin']]
    joints = skin['joints']
    ibm = acc(skin['inverseBindMatrices']).reshape(-1, 4, 4).transpose(0, 2, 1)   # column-major -> rows
    pivots = np.array([np.linalg.inv(m)[:3, 3] for m in ibm])
    parent_node = {}
    for i, n in enumerate(j['nodes']):
        for c in n.get('children', []):
            parent_node[c] = i
    jidx = {nd: k for k, nd in enumerate(joints)}
    parent = [jidx.get(parent_node.get(nd), -1) for nd in joints]
    children = [[] for _ in joints]
    for k, p in enumerate(parent):
        if p >= 0:
            children[p].append(k)

    # Merge the fingers into the hand: a hand is a joint with 4+ children (finger chains).
    hands = [k for k in range(len(joints)) if len(children[k]) >= 4]
    keep_of = list(range(len(joints)))
    for h in hands:
        stack = list(children[h])
        while stack:
            c = stack.pop()
            keep_of[c] = h
            stack += children[c]
    kept = [k for k in range(len(joints)) if keep_of[k] == k]
    new_index = {k: i for i, k in enumerate(kept)}
    kparent = []
    for k in kept:
        p = parent[k]
        while p >= 0 and keep_of[p] != p:
            p = parent[p]
        kparent.append(new_index[p] if p >= 0 else -1)

    # Name the bones from the structure of a humanoid rig (front = +z, so the character's left = +x).
    def has_hand(k):
        return any(_is_desc(h, k, parent) for h in hands)

    def chain_from(k):
        out = [k]
        while len(children[out[-1]]) == 1:
            out.append(children[out[-1]][0])
        return out

    def side(k):
        return 'L' if pivots[k][0] > 0 else 'R'

    names = {}
    root = next(k for k in range(len(joints)) if parent[k] < 0)
    names[root] = 'ROOT'
    chest = next(k for k in kept if sum(1 for c in children[k] if has_hand(c)) == 2)
    names[chest] = 'CHEST'
    spine = []
    a = parent[chest]
    while a >= 0 and len(children[a]) == 1 and a != root:
        spine.insert(0, a)
        a = parent[a]
    pelvis = a
    names[pelvis] = 'PELVIS' if pelvis != root else 'ROOT'
    for i, k in enumerate(spine):
        names[k] = f'SPINE{i}'
    for c in children[chest]:
        if has_hand(c):
            for nm, k in zip(['CLAVICLE', 'UPPERARM', 'FOREARM', 'WRIST'], chain_from(c)):
                names[k] = f'{nm}_{side(c)}'
            names[next(h for h in hands if _is_desc(h, c, parent))] = f'HAND_{side(c)}'
        else:
            for nm, k in zip(['NECK', 'HEAD', 'HEAD_END'], chain_from(c)):
                names[k] = nm
    for c in children[pelvis]:
        if c in spine or c == chest:
            continue
        for nm, k in zip(['THIGH', 'SHIN', 'FOOT', 'TOE', 'TOE_END'], chain_from(c)):
            names[k] = f'{nm}_{side(c)}'

    # --- weld + decimate with MeshLab --------------------------------------------------------------
    m = ml.Mesh(vertex_matrix=P, face_matrix=F, v_tex_coords_matrix=UV)
    ms = ml.MeshSet()
    ms.add_mesh(m)
    ms.apply_filter('compute_texcoord_transfer_vertex_to_wedge')
    ms.apply_filter('meshing_merge_close_vertices', threshold=ml.PercentageValue(0.001))
    print(f'welded: {ms.current_mesh().vertex_number()} vertices')
    if len(F) > args.tris:
        ms.apply_filter('meshing_decimation_quadric_edge_collapse_with_texture',
                        targetfacenum=args.tris, qualitythr=0.4, extratcoordw=1.0,
                        preserveboundary=True, optimalplacement=True, planarquadric=True)
    ms.apply_filter('compute_normal_per_vertex')
    cm = ms.current_mesh()
    V = cm.vertex_matrix()
    N = cm.vertex_normal_matrix()
    FF = cm.face_matrix()
    WUV = cm.wedge_tex_coord_matrix().reshape(-1, 3, 2)
    print(f'decimated: {len(V)} vertices, {len(FF)} triangles')

    # split vertices per (position, uv) corner
    key_to_out = {}
    out_pos, out_nrm, out_uv, out_src = [], [], [], []
    tris = np.zeros_like(FF)
    for t in range(len(FF)):
        for c in range(3):
            vi = int(FF[t, c])
            u, v = WUV[t, c]
            key = (vi, int(round(u * 65535)), int(round(v * 65535)))
            o = key_to_out.get(key)
            if o is None:
                o = len(out_pos)
                key_to_out[key] = o
                out_pos.append(V[vi]); out_nrm.append(N[vi]); out_uv.append((u, v)); out_src.append(vi)
            tris[t, c] = o
    out_pos = np.array(out_pos); out_nrm = np.array(out_nrm); out_uv = np.array(out_uv)
    if len(out_pos) > 65535:
        sys.exit('too many vertices for 16-bit indices: lower --tris')

    # skin weights from the nearest original vertex, folded onto the kept bones
    tree = cKDTree(P)
    _, near = tree.query(out_pos)
    b0 = np.zeros(len(out_pos), np.uint8); b1 = np.zeros(len(out_pos), np.uint8); w0 = np.zeros(len(out_pos), np.uint8)
    for i, n in enumerate(near):
        acc_w = {}
        for jn, w in zip(JN[n], WT[n]):
            if w <= 0:
                continue
            k = new_index[keep_of[jn]]
            acc_w[k] = acc_w.get(k, 0) + w
        best = sorted(acc_w.items(), key=lambda kv: -kv[1])[:2] or [(0, 1.0)]
        if len(best) == 1:
            best.append((best[0][0], 0.0))
        s = best[0][1] + best[1][1]
        b0[i], b1[i] = best[0][0], best[1][0]
        w0[i] = int(round(255 * best[0][1] / s))

    # --- texture ---------------------------------------------------------------------------------
    mat = j['materials'][prim.get('material', 0)]
    tex_i = mat['pbrMetallicRoughness']['baseColorTexture']['index']
    img_i = j['textures'][tex_i]['source']
    img_full = Image.open(io.BytesIO(view(j['images'][img_i]['bufferView']))).convert('RGB')
    full_rw = np.array(img_full)                    # rig_repair repaints the palms in it
    out_name = {new_index[k]: names[k] for k in kept if k in names}
    bone_parent = list(kparent)
    bone_pivot = [tuple(pivots[k]) for k in kept]
    rig_cfg = json.load(open(args.face)).get('rig') if args.face else None
    hands = None
    if rig_cfg is not None:
        keep = rig_repair(out_pos, out_nrm, out_uv, full_rw, b0, b1, w0, out_name, bone_parent, bone_pivot, rig_cfg, tris)
        tris = tris[keep]
        hands = hand_centres(out_pos, out_uv, full_rw, b0, out_name)
    img = Image.fromarray(full_rw).resize((args.tex, args.tex), Image.BOX)
    face = None
    if args.face:
        face = face_variants(P, UV, F, full_rw, json.load(open(args.face)), args.tex, args.out)
    img.save(args.out + '_texture.png')
    px = np.asarray(img).astype(np.uint16)
    tex565 = ((px[..., 0] >> 3) << 11) | ((px[..., 1] >> 2) << 5) | (px[..., 2] >> 3)

    # --- write C ---------------------------------------------------------------------------------
    lo, hi = out_pos.min(0), out_pos.max(0)
    nm = args.name
    base = os.path.basename(args.out)
    with open(args.out + '.h', 'w') as h:
        h.write('/* Generated by scripts/glb_to_model.py from %s - do not edit, do not commit. */\n' % os.path.basename(args.glb))
        h.write('#pragma once\n#include <stdint.h>\n\n')
        h.write(f'#define {nm.upper()}_VERTS {len(out_pos)}\n#define {nm.upper()}_TRIS {len(tris)}\n')
        h.write(f'#define {nm.upper()}_BONES {len(bone_parent)}\n#define {nm.upper()}_TEX {args.tex}\n')
        if rig_cfg is not None:
            h.write(f'#define {nm.upper()}_RIG 1   /* arms freed from the wool, ears and jaw added */\n')
        if hands:
            h.write('/* palms to fill the hands (Meshy curled them into rings): centre, radii, colour; 0 = L, 1 = R */\n')
            for k, a in enumerate(('X', 'Y', 'Z')):
                h.write(f'#define {nm.upper()}_PALM_{a}(i) ((i) == 0 ? {hands[0][k]:.4f}f : {hands[1][k]:.4f}f)\n')
                h.write(f'#define {nm.upper()}_PALM_R{a}(i) ((i) == 0 ? {hands[0][3 + k]:.4f}f : {hands[1][3 + k]:.4f}f)\n')
            h.write(f'#define {nm.upper()}_PALM_RGB 0x%02X%02X%02X\n' % hands[0][6])
        h.write(f'#define {nm.upper()}_MIN_Y {lo[1]:.5f}f\n#define {nm.upper()}_MAX_Y {hi[1]:.5f}f\n\n')
        for i in sorted(out_name):
            h.write(f'#define {nm.upper()}_B_{out_name[i]} {i}\n')
        h.write('\nextern const float    %s_pos[][3];\nextern const int8_t   %s_nrm[][3];\n' % (nm, nm))
        h.write('extern const uint16_t %s_uv[][2];\nextern const uint8_t  %s_skin[][3];   /* bone a, bone b, weight of a (0..255) */\n' % (nm, nm))
        h.write('extern const uint16_t %s_tri[][3];\nextern const int8_t   %s_bone_parent[];\n' % (nm, nm))
        h.write('extern const float    %s_bone_pivot[][3];\nextern const uint16_t %s_texture[];\n' % (nm, nm))
        if face:
            U = nm.upper()
            h.write('\n/* Face variants: patches of the texture to copy in. Variant k of a patch = px + k*w*h. */\n')
            h.write(f'#define {U}_FACE 1\n')
            h.write(f'#define {U}_EYE_VARIANTS {len(EYE_VARIANTS)}      /* ' + ', '.join(EYE_VARIANTS) + ' */\n')
            h.write(f'#define {U}_BROW_VARIANTS {len(BROW_VARIANTS)}     /* ' + ', '.join(BROW_VARIANTS) + ' */\n')
            h.write(f'#define {U}_MOUTH_VARIANTS {len(MOUTH_VARIANTS)}   /* ' + ', '.join(MOUTH_VARIANTS) + ' */\n')
            h.write(f'#define {U}_EYE_PATCHES {len(face["eye"])}\n#define {U}_BROW_PATCHES {len(face["brow"])}\n#define {U}_MOUTH_PATCHES {len(face["mouth"])}\n')
            nx, ny, nz = face['nose']
            h.write(f'#define {U}_NOSE_X {nx:.4f}f\n#define {U}_NOSE_Y {ny:.4f}f\n#define {U}_NOSE_Z {nz:.4f}f\n')
            ex = face['eyes']
            for axis, a in enumerate('XYZ'):
                h.write(f'#define {U}_EYE_{a}(i) ((i) == 0 ? {ex[0][axis]:.4f}f : {ex[1][axis]:.4f}f)\n')
            mx, my, mz = face['mouth_pos']
            h.write(f'#define {U}_MOUTH_X {mx:.4f}f\n#define {U}_MOUTH_Y {my:.4f}f\n#define {U}_MOUTH_Z {mz:.4f}f\n')
            h.write('typedef struct { uint16_t x, y, w, h; uint32_t px; } %s_patch_t;\n' % nm)
            h.write('extern const %s_patch_t %s_eye_patch[];\nextern const %s_patch_t %s_brow_patch[];\nextern const %s_patch_t %s_mouth_patch[];\n' % (nm, nm, nm, nm, nm, nm))
            h.write('extern const uint16_t %s_patch_px[];\n' % nm)
    with open(args.out + '.c', 'w') as c:
        c.write('/* Generated by scripts/glb_to_model.py - do not edit, do not commit. */\n')
        c.write(f'#include "{base}.h"\n\n')
        c.write(f'const float {nm}_pos[][3] = {{\n')
        c.write(',\n'.join('{%.5ff,%.5ff,%.5ff}' % tuple(p) for p in out_pos) + '};\n')
        n8 = np.clip(np.round(out_nrm / np.maximum(np.linalg.norm(out_nrm, axis=1, keepdims=True), 1e-9) * 127), -127, 127).astype(int)
        c.write(f'const int8_t {nm}_nrm[][3] = {{\n' + ','.join('{%d,%d,%d}' % tuple(n) for n in n8) + '};\n')
        uv16 = np.clip(np.round(out_uv * 65535), 0, 65535).astype(int)
        c.write(f'const uint16_t {nm}_uv[][2] = {{\n' + ','.join('{%d,%d}' % tuple(u) for u in uv16) + '};\n')
        c.write(f'const uint8_t {nm}_skin[][3] = {{\n' + ','.join('{%d,%d,%d}' % (a, b, w) for a, b, w in zip(b0, b1, w0)) + '};\n')
        c.write(f'const uint16_t {nm}_tri[][3] = {{\n' + ','.join('{%d,%d,%d}' % tuple(t) for t in tris) + '};\n')
        c.write(f'const int8_t {nm}_bone_parent[] = {{' + ','.join(str(p) for p in bone_parent) + '};\n')
        c.write(f'const float {nm}_bone_pivot[][3] = {{\n' + ',\n'.join('{%.5ff,%.5ff,%.5ff}' % tuple(p) for p in bone_pivot) + '};\n')
        c.write(f'const uint16_t {nm}_texture[] = {{\n')
        flat = tex565.reshape(-1)
        for r in range(0, len(flat), 24):
            c.write(','.join('0x%04X' % x for x in flat[r:r + 24]) + ',\n')
        c.write('};\n')
        if face:
            for key in ('eye', 'brow', 'mouth'):
                c.write(f'const {nm}_patch_t {nm}_{key}_patch[] = {{' +
                        ','.join('{%d,%d,%d,%d,%d}' % r for r in face[key]) + '};\n')
            c.write(f'const uint16_t {nm}_patch_px[] = {{\n')
            pool = face['pool']
            for r in range(0, len(pool), 24):
                c.write(','.join('0x%04X' % x for x in pool[r:r + 24]) + ',\n')
            c.write('};\n')
    print(f'output: {len(out_pos)} vertices, {len(tris)} triangles, {len(kept)} bones, texture {args.tex}x{args.tex}')
    for i, k in enumerate(kept):
        print(f'  bone {i:2d} {names.get(k, "?"):12s} parent {kparent[i]:2d} pivot {np.round(pivots[k], 3)}')
    print(f'height {lo[1]:.3f} .. {hi[1]:.3f}, written {args.out}.c/.h')


# 'open' = the model's own big white eyes (strong moments); 'dot' = 懒羊羊's usual small black dot eyes;
# 'half' = sleepy: a heavy lid line over half a dot
# 'squeeze' = "> <" (anger, pain, effort); 'ring' = tiny white rings with a dot (screaming, terrified)
EYE_VARIANTS = ['open', 'half', 'closed', 'happy', 'dot', 'squeeze', 'ring']
# the model's own brows, then the cartoon's: angry V, worried (inner ends up), raised high, one raised (confused)
BROW_VARIANTS = ['normal', 'angry', 'worried', 'up', 'one']
# + grin (teeth smile), teeth (clenched, angry), scream (huge, top teeth, tongue), wavy (sad/pain),
#   frown, pout ("3"), flat (bored)
MOUTH_VARIANTS = ['closed', 'half', 'open', 'O', 'smile', 'grin', 'teeth', 'scream', 'wavy', 'frown', 'pout', 'flat']


def to565(a):
    a = a.astype(np.uint16)
    return ((a[..., 0] >> 3) << 11) | ((a[..., 1] >> 2) << 5) | (a[..., 2] >> 3)


def face_variants(P, UV, F, full, face, N, out):
    """Paint eye / mouth variants on the full-resolution texture, drawn in front-view model coordinates so the
    drawing runs across texture seams, and return the changed patches at N x N.

    Returns {'eye': [(x,y,w,h,offset)...], 'mouth': [...], 'pool': [rgb565...], 'nose': (x,y,z)}."""
    from scipy import ndimage
    T = full.shape[0]
    eyes, mouth, nose = face['eyes'], face['mouth'], face['nose']
    line = np.array(face.get('line_color', [55, 38, 32]), np.uint8)
    fx = [e['x'] for e in eyes] + [mouth['x'], nose['x']]
    fy = [e['y'] for e in eyes] + [mouth['y'], nose['y']]
    x0, x1, y0, y1 = min(fx) - 0.2, max(fx) + 0.2, min(fy) - 0.12, max(fy) + 0.22   # up to the brows

    # 3D position of every face texel: rasterise the front-facing face triangles in texture space
    A, B, C = P[F[:, 0]], P[F[:, 1]], P[F[:, 2]]
    cen = (A + B + C) / 3
    nz = np.cross(B - A, C - A)
    nz = nz[:, 2] / np.maximum(np.linalg.norm(nz, axis=1), 1e-12)
    sel = np.where((cen[:, 0] > x0) & (cen[:, 0] < x1) & (cen[:, 1] > y0) & (cen[:, 1] < y1) & (nz > 0.1))[0]
    pos = np.full((T, T, 3), np.nan, np.float32)
    for t in sel:
        uv = UV[F[t]] * T
        p = P[F[t]]
        ax, ay = np.floor(uv.min(0)).astype(int)
        bx, by = np.ceil(uv.max(0)).astype(int)
        xs, ys = np.meshgrid(np.arange(ax, bx + 1), np.arange(ay, by + 1))
        px, py = xs + 0.5, ys + 0.5
        (u0, v0), (u1, v1), (u2, v2) = uv
        d = (v1 - v2) * (u0 - u2) + (u2 - u1) * (v0 - v2)
        if abs(d) < 1e-12:
            continue
        l1 = ((v1 - v2) * (px - u2) + (u2 - u1) * (py - v2)) / d
        l2 = ((v2 - v0) * (px - u2) + (u0 - u2) * (py - v2)) / d
        l3 = 1 - l1 - l2
        m = (l1 >= -0.02) & (l2 >= -0.02) & (l3 >= -0.02) & (xs >= 0) & (ys >= 0) & (xs < T) & (ys < T)
        pos[ys[m], xs[m]] = l1[m, None] * p[0] + l2[m, None] * p[1] + l3[m, None] * p[2]

    ty, tx = np.where(~np.isnan(pos[..., 0]))
    X, Y, Z = pos[ty, tx, 0], pos[ty, tx, 1], pos[ty, tx, 2]
    # keep only texels visible from the front (a z-buffer on a fine grid)
    cell = 0.003
    gx = ((X - x0) / cell).astype(int)
    gy = ((Y - y0) / cell).astype(int)
    key = gy * 10000 + gx
    zmax = {}
    for k, z in zip(key, Z):
        if z > zmax.get(k, -9):
            zmax[k] = z
    vis = np.array([z >= zmax[k] - 0.012 for k, z in zip(key, Z)])
    # around the eyes keep the texels hidden from straight ahead too (the socket's upper slope): seen
    # from above, as when he sleeps with his head down, they would still show the open eye
    for e in eyes:
        d = ((X - e['x']) / e['rx']) ** 2 + ((Y - e['y']) / e['ry']) ** 2
        vis |= (d < 1.6) & (Z > 0)
    ty, tx, X, Y, Z = ty[vis], tx[vis], X[vis], Y[vis], Z[vis]
    orig = full[ty, tx].astype(np.int32)

    # skin colour: a ring around the eyes, without dark lines or white
    ring = np.zeros(len(X), bool)
    for e in eyes:
        d = ((X - e['x']) / e['rx']) ** 2 + ((Y - e['y']) / e['ry']) ** 2
        ring |= (d > 1.4) & (d < 2.2)
    sm = orig.sum(1)
    skin = np.median(orig[ring & (sm > 300) & (sm < 690)], axis=0).astype(np.uint8)
    print(f'face: {len(X)} texels, skin colour {tuple(skin)}')

    if os.environ.get('FACE_DUMP'):                 # debugging: the face texels in model coordinates
        np.savez(os.environ['FACE_DUMP'], X=X, Y=Y, Z=Z, orig=orig, skin=skin)
    th = 0.0075                                     # line thickness, model units

    def erase(col, s, t):
        """Skin over the whole painted eye, its outline included, fading into the face at the edge so no
        ring is left (a hard edge or the outline's last pixels read as an open eye under a heavy lid)."""
        r2 = s * s + t * t
        w = np.clip((1.45 - r2) / 0.35, 0, 1)[:, None]      # 1 up to r^2 = 1.1, 0 from 1.45
        m = r2 < 1.45
        col[m] = (col[m] * (1 - w[m]) + skin * w[m]).astype(np.uint8)

    dot_c = np.array([24, 18, 16], np.uint8)
    white = np.array([255, 255, 255], np.uint8)
    gap = np.array([170, 150, 150], np.uint8)       # the line between the teeth: soft, or they turn grey

    def seg(col, a, b, w, mask=None):
        """A line from a to b (model units), w thick."""
        ax, ay = a
        dx, dy = b[0] - ax, b[1] - ay
        L2 = dx * dx + dy * dy
        u = np.clip(((X - ax) * dx + (Y - ay) * dy) / L2, 0, 1)
        d2 = (X - ax - u * dx) ** 2 + (Y - ay - u * dy) ** 2
        m = d2 < (w / 2) ** 2
        if mask is not None:
            m &= mask
        col[m] = line

    def curve(col, xs, ys, w):
        for i in range(len(xs) - 1):
            seg(col, (xs[i], ys[i]), (xs[i + 1], ys[i + 1]), w)

    # --- brows: the model paints thin arcs above the eyes (measured: x 0.06..0.187, y 1.182..1.216)
    BROW_Y, BROW_H, BROW_IN, BROW_OUT = 1.188, 0.026, 0.062, 0.185

    def paint_brows(col, variant):
        if variant == 'normal':
            return
        for e in eyes:
            k = 1 if e['x'] > 0 else -1               # +1: the brow on the right of the picture
            cx = k * (BROW_IN + BROW_OUT) / 2
            hw = (BROW_OUT - BROW_IN) / 2
            m = (abs(X - cx) < hw + 0.016) & (Y > BROW_Y - 0.03) & (Y < BROW_Y + BROW_H + 0.03)
            col[m] = skin
            xs = np.linspace(cx - hw, cx + hw, 14)
            u = (xs - cx) / hw                        # -1 .. 1, left to right in the picture
            inner = -u * k                            # +1 at the inner end (towards the nose)
            if variant == 'angry':                    # inner end down: "\ /"
                ys = BROW_Y + 0.012 - 0.022 * inner + 0.006 * (1 - u * u)
            elif variant == 'worried':                # inner end up: "/ \"
                ys = BROW_Y + 0.004 + 0.020 * inner + 0.010 * (1 - u * u)
            elif variant == 'up':                     # surprised: higher, rounder
                ys = BROW_Y + 0.010 + (BROW_H + 0.006) * (1 - u * u)
            else:                                     # 'one': the left brow raised, the right one flat
                ys = (BROW_Y + 0.008 + (BROW_H + 0.004) * (1 - u * u)) if k < 0 else (BROW_Y + 0.002 + 0.004 * (1 - u * u))
            curve(col, xs, ys, th * 1.2)

    def paint_eye(col, e, variant):
        s = (X - e['x']) / e['rx']
        t = (Y - e['y']) / e['ry']
        inside = s * s + t * t <= 1.15                # a little past the drawn outline, so no trace is left
        dot_r, dot_y = 0.36, -0.05                  # dot radius and centre, in eye radii (the cartoon's small dots)
        if variant == 'dot':                        # the usual 懒羊羊 eye: a small black dot
            erase(col, s, t)
            col[s * s + (t - dot_y) ** 2 <= dot_r * dot_r] = dot_c
        elif variant == 'half':                     # sleepy: a heavy, slightly drooping lid over half a dot
            erase(col, s, t)
            yl = e['y'] + (dot_y + 0.02) * e['ry'] - 0.10 * e['ry'] * s * s
            col[(s * s + (t - dot_y) ** 2 <= dot_r * dot_r) & (Y < yl)] = dot_c
            col[(abs(s) < 0.62) & (abs(Y - yl) < th * 1.1)] = line
        elif variant == 'closed':                   # a soft "u" line through the middle of the eye
            erase(col, s, t)
            yc = e['y'] - 0.05 * e['ry'] + 0.28 * e['ry'] * s * s
            col[(abs(s) < 0.9) & (abs(Y - yc) < th * 1.1)] = line
        elif variant == 'happy':                    # "^"
            erase(col, s, t)
            yc = e['y'] + 0.05 * e['ry'] - 0.40 * e['ry'] * s * s
            col[(abs(s) < 0.8) & (abs(Y - yc) < th * 1.2)] = line
        elif variant == 'squeeze':                  # ">" / "<": the point towards the nose
            erase(col, s, t)
            k = 1 if e['x'] < 0 else -1
            tip = (e['x'] + k * 0.45 * e['rx'], e['y'])
            for dy in (0.42, -0.42):
                seg(col, (e['x'] - k * 0.55 * e['rx'], e['y'] + dy * e['ry']), tip, th * 1.25)
        elif variant == 'ring':                     # tiny white ring with a dot (the scream)
            erase(col, s, t)
            r = np.sqrt(s * s + (t + 0.05) ** 2)
            col[r <= 0.40] = white
            col[(r > 0.40) & (r <= 0.40 + th / e['rx'] * 1.1)] = line
            col[r <= 0.17] = dot_c

    dark_red, tongue = np.array([115, 30, 42], np.uint8), np.array([228, 108, 118], np.uint8)

    def paint_mouth(col, variant):
        mx, my, w = mouth['x'], mouth['y'], mouth['w']
        if variant == 'closed':
            return
        col[(abs(X - mx) < w * 1.25) & (abs(Y - my) < 0.02)] = skin          # erase the painted line
        if variant in ('grin', 'teeth', 'scream', 'wavy', 'frown', 'pout', 'flat'):
            paint_mouth2(col, variant, mx, my, w)
            return
        if variant == 'smile':                      # open "D" smile: flat top, round bottom
            a, b, cy = w * 1.05, 0.052, my + 0.008
            d = ((X - mx) / a) ** 2 + ((Y - cy) / b) ** 2
            do = ((X - mx) / (a + th)) ** 2 + ((Y - cy) / (b + th)) ** 2
            inside, outer = (d <= 1) & (Y <= cy), (do <= 1) & (Y <= cy + th)
        else:
            a, b, cy = {'half': (w * 0.72, 0.026, my - 0.006),          # the cartoon's talking mouths are big
                        'open': (w * 0.82, 0.050, my - 0.020),
                        'O': (0.034, 0.044, my - 0.014)}[variant]
            d = ((X - mx) / a) ** 2 + ((Y - cy) / b) ** 2
            do = ((X - mx) / (a + th)) ** 2 + ((Y - cy) / (b + th)) ** 2
            inside, outer = d <= 1, do <= 1
        col[outer] = line
        col[inside] = dark_red
        col[inside & (Y < cy - b * 0.35)] = tongue

    def paint_mouth2(col, variant, mx, my, w):
        if variant == 'grin':                       # wide toothy smile: flat top, round bottom, all teeth
            a, b, cy = w * 1.15, 0.046, my + 0.010
            d = ((X - mx) / a) ** 2 + ((Y - cy) / b) ** 2
            inside = (d <= 1) & (Y <= cy)
            outer = (((X - mx) / (a + th)) ** 2 + ((Y - cy) / (b + th)) ** 2 <= 1) & (Y <= cy + th)
            col[outer] = line
            col[inside] = white
            col[inside & (abs(Y - (cy - b * 0.45)) < th * 0.35)] = gap          # between the teeth
        elif variant == 'teeth':                    # clenched, angry: a wide band of teeth, two small fangs
            a, b, cy = w * 1.05, 0.024, my - 0.006
            box = (abs(X - mx) <= a) & (abs(Y - cy) <= b)
            rnd = box & ~((abs(X - mx) > a - b) & (((abs(X - mx) - (a - b)) ** 2 + (Y - cy) ** 2) > b * b))
            outer = (abs(X - mx) <= a + th) & (abs(Y - cy) <= b + th)
            outer &= ~((abs(X - mx) > a - b) & (((abs(X - mx) - (a - b)) ** 2 + (Y - cy) ** 2) > (b + th) ** 2))
            col[outer] = line
            col[rnd] = white
            col[rnd & (abs(Y - cy) < th * 0.35)] = gap
            for fx in (-0.55, 0.55):                # fangs: little points up from the lower teeth
                fxx = mx + fx * a
                tri = rnd & (Y > cy) & (abs(X - fxx) < (cy + b * 0.95 - Y) * 0.6)
                col[tri & (abs(X - fxx) > (cy + b * 0.95 - Y) * 0.6 - th * 0.5)] = line
        elif variant == 'scream':                   # huge: dark red, a row of top teeth (one missing), tongue
            a, b, cy = w * 1.75, 0.080, my - 0.036
            d = ((X - mx) / a) ** 2 + ((Y - cy) / b) ** 2
            inside = (d <= 1) & (Y <= cy + b * 0.55)
            outer = (((X - mx) / (a + th * 1.4)) ** 2 + ((Y - cy) / (b + th * 1.4)) ** 2 <= 1) & (Y <= cy + b * 0.55 + th * 1.4)
            col[outer] = line
            col[inside] = dark_red
            teeth = inside & (Y > cy + b * 0.28)
            col[teeth] = white
            col[teeth & (abs(X - (mx + a * 0.45)) < 0.007)] = dark_red          # the missing tooth
            tg = inside & ((((X - mx) / (a * 0.72)) ** 2 + ((Y - (cy - b * 0.75)) / (b * 0.5)) ** 2) <= 1)
            col[tg] = tongue
        elif variant == 'wavy':                     # sad / pain: a wobbly mouth, corners down
            a = w * 1.05
            u = (X - mx) / a
            wob = 0.005 * np.sin(u * np.pi * 3.0)
            mid = my - 0.006 - 0.014 * u * u
            top, bot = mid + 0.012 + wob, mid - 0.012 + wob
            inside = (abs(u) <= 1) & (Y <= top) & (Y >= bot)
            edge = (abs(u) <= 1 + th / a) & (Y <= top + th) & (Y >= bot - th)
            col[edge] = line
            col[inside] = tongue
        elif variant == 'frown':                    # small "︿"
            xs = np.linspace(mx - w * 0.7, mx + w * 0.7, 14)
            u = (xs - mx) / (w * 0.7)
            curve(col, xs, my - 0.010 + 0.022 * (1 - u * u), th * 2.6)
        elif variant == 'pout':                     # "3": puckered, grumbling or thinking
            for cyy in (my + 0.014, my - 0.014):
                r = np.sqrt((X - (mx - 0.003)) ** 2 + (Y - cyy) ** 2)
                col[(abs(r - 0.014) < th * 1.3) & (X >= mx - 0.008)] = line
        elif variant == 'flat':                     # bored: a short line, a bit to one side
            seg(col, (mx - w * 0.3, my + 0.004), (mx + w * 0.75, my - 0.004), th * 2.6)

    def downsample(col):
        img = full.copy()
        img[ty, tx] = col
        return np.asarray(Image.fromarray(img).resize((N, N), Image.BOX))

    base = np.asarray(Image.fromarray(full).resize((N, N), Image.BOX)).astype(np.int32)
    result = {'pool': []}
    previews = []
    taken = np.zeros((N, N), bool)               # texels covered by an earlier feature's patches
    for key, variants, painter in (('eye', EYE_VARIANTS, lambda col, v: [paint_eye(col, e, v) for e in eyes]),
                                   ('brow', BROW_VARIANTS, paint_brows),
                                   ('mouth', MOUTH_VARIANTS, paint_mouth)):
        imgs = []
        for v in variants:
            col = orig.astype(np.uint8).copy()
            painter(col, v)
            imgs.append(downsample(col).astype(np.int32))
        previews += imgs[1:]
        raw = np.zeros((N, N), bool)
        for im in imgs:
            raw |= np.abs(im - base).sum(2) > 0
        if (raw & taken).any():
            print(f'face: WARNING {key} changes {int((raw & taken).sum())} texels another feature uses')
        changed = ndimage.binary_dilation(raw) & ~taken
        lab, n = ndimage.label(changed)
        boxes = []
        for sl in ndimage.find_objects(lab):
            y, x = sl[0].start, sl[1].start
            h, w = sl[0].stop - y, sl[1].stop - x
            if taken[y:y + h, x:x + w].any():           # the box would cover another feature: rows of texels
                for yy in range(y, y + h):
                    row = changed[yy, x:x + w]
                    xx = 0
                    while xx < w:
                        if not row[xx]:
                            xx += 1
                            continue
                        x2 = xx
                        while x2 < w and row[x2]:
                            x2 += 1
                        boxes.append((x + xx, yy, x2 - xx, 1))
                        xx = x2
            else:
                boxes.append((x, y, w, h))
        rects = []
        for (x, y, w, h) in boxes:
            off = len(result['pool'])
            for im in imgs:
                result['pool'] += [int(v) for v in to565(im[y:y + h, x:x + w].astype(np.uint8)).reshape(-1)]
            rects.append((x, y, w, h, off))
            taken[y:y + h, x:x + w] = True
        result[key] = rects
        print(f'face: {key}: {len(variants)} variants, {len(rects)} patches, {sum(r[2] * r[3] for r in rects)} px each')

    def surface_z(x, y, r=0.03):
        m = (abs(X - x) < r) & (abs(Y - y) < r)
        return float(Z[m].max()) if m.any() else 0.5
    result['nose'] = (float(nose['x']), float(nose['y']), surface_z(nose['x'], nose['y']))
    result['eyes'] = [(float(e['x']), float(e['y']), surface_z(e['x'], e['y'], e['rx'])) for e in eyes]
    result['mouth_pos'] = (float(mouth['x']), float(mouth['y']), surface_z(mouth['x'], mouth['y']))
    return result


def hand_centres(P, UV, full, b0, name):
    """Meshy curled the hands into loose rings: with the arm up you look through the hand where the palm
    should be. The board fills it with a skin-coloured palm (a small ellipsoid on the hand bone), placed
    and sized from the hand's own skin vertices. Returns [(x, y, z, rx, ry, rz, rgb)] for L, R."""
    T = full.shape[0]
    idx = {v: k for k, v in name.items()}
    out = []
    for n in ('HAND_L', 'HAND_R'):
        if n not in idx:
            return None
        hv = np.where(b0 == idx[n])[0]
        col = full[np.clip((UV[hv, 1] * T).astype(int), 0, T - 1), np.clip((UV[hv, 0] * T).astype(int), 0, T - 1)].astype(int)
        skin = (col[:, 0] - col[:, 2]) > 40                 # skin-coloured, not wool
        p = P[hv[skin]]
        lo, hi = np.percentile(p, 15, axis=0), np.percentile(p, 85, axis=0)
        c = (lo + hi) / 2
        r = np.maximum((hi - lo) / 2 * np.array([1.6, 1.15, 1.0]), [0.022, 0.024, 0.03])   # a full palm, not a sliver
        rgb = tuple(int(v) for v in np.median(col[skin], axis=0))
        out.append((*c, *r, rgb))
        print(f'hand: {n} palm centre {np.round(c, 3)} radii {np.round(r, 3)} colour {rgb}')
    return out


def rig_repair(P, NRM, UV, full, b0, b1, w0, name, parent, pivot, cfg, tris):
    """Make the Meshy rig usable for acting, in place on the output skin (b0, b1, w0) and bone lists.

    - arms: the body wool skinned to the upper arm / forearm / hand goes to the chest, so raising an arm
      no longer tears the wool open; only the skin-coloured arm stub stays on the arm bones.
    - ears: the dark brown ears on the sides of the head get their own bones (EAR_L / EAR_R).
    - jaw: the chin below the mouth line gets a JAW bone, with a soft falloff up to the mouth, so the
      mouth can really open (yawn, shout, laugh).
    - the hair tuft on top (HEAD_END) is renamed CURL."""
    T = full.shape[0]
    col = full[np.clip((UV[:, 1] * T).astype(int), 0, T - 1), np.clip((UV[:, 0] * T).astype(int), 0, T - 1)].astype(int)
    lum = col.sum(1)
    # wool: bright and colourless. Light skin (the palms' highlights) is as bright but pinkish (red >> blue);
    # counted as wool it went to the chest and the arm cut then removed the palms.
    white = (lum > cfg.get('wool_lum', 640)) & ((col[:, 0] - col[:, 2]) < cfg.get('skin_red_blue', 40))
    idx = {v: k for k, v in name.items()}
    X, Y, Z = P[:, 0], P[:, 1], P[:, 2]

    def put(i, a, wa, b=None):                      # vertex i: bone a with weight wa, the rest to b
        b = a if b is None else b
        b0[i], b1[i], w0[i] = a, b, int(round(255 * max(0.0, min(1.0, wa))))

    def add_bone(nm, par, piv):
        parent.append(idx[par])
        pivot.append(tuple(float(x) for x in piv))
        name[len(parent) - 1] = nm
        idx[nm] = len(parent) - 1
        return idx[nm]

    # arms
    arm = {idx[n] for n in ('UPPERARM_L', 'UPPERARM_R', 'FOREARM_L', 'FOREARM_R', 'WRIST_L', 'WRIST_R', 'HAND_L', 'HAND_R')
           if n in idx}
    chest = idx['CHEST']
    inner = cfg.get('arm_inner_x', 0.265)
    moved = 0
    for i in range(len(P)):
        if b0[i] not in arm and b1[i] not in arm:
            continue
        if white[i] or abs(X[i]) < inner:
            a, b, w = int(b0[i]), int(b1[i]), w0[i] / 255.0
            a = chest if a in arm else a
            b = chest if b in arm else b
            if a == b:
                w = 1.0
            put(i, a, w, b)
            moved += 1
    print(f'rig: {moved} wool vertices taken off the arms')
    # the skin-coloured arm stub: its top must follow the upper arm too (not the clavicle / chest), or it
    # stretches into a thin strip when the arm goes up
    rigid = 0
    for side, sgn in (('L', 1), ('R', -1)):
        ua = idx.get('UPPERARM_' + side)
        cl = idx.get('CLAVICLE_' + side)
        if ua is None:
            continue
        for i in np.where(~white & (sgn * X >= inner) & (Y > cfg.get('arm_min_y', 0.30)) & (Y < cfg.get('arm_max_y', 0.60)))[0]:
            a, b = int(b0[i]), int(b1[i])
            if a in (cl, chest) or b in (cl, chest) or a in arm or b in arm:
                a = ua if a in (cl, chest) else a
                b = ua if b in (cl, chest) else b
                put(i, a, w0[i] / 255.0 if a != b else 1.0, b)
                rigid += 1
    print(f'rig: {rigid} arm vertices made to follow the arm')
    # cut the triangles that weld the arm to the body (they would stretch into strips; the wool hides the seam)
    w = w0 / 255.0
    armness = np.where(np.isin(b0, list(arm)), w, 0) + np.where(np.isin(b1, list(arm)), 1 - w, 0)
    ta = armness[tris]
    keep = (ta.max(1) - ta.min(1)) < cfg.get('arm_cut', 0.6)
    print(f'rig: {int((~keep).sum())} triangles between arm and body cut')
    # ears
    head = idx['HEAD']
    e = cfg.get('ears', {'min_y': 1.33, 'min_abs_x': 0.3, 'max_z': 0.2, 'max_lum': 420,
                         'pivot': [0.34, 1.42, 0.09]})
    for side, sgn in (('L', 1), ('R', -1)):
        px, py, pz = e['pivot']
        b = add_bone('EAR_' + side, 'HEAD', (sgn * px, py, pz))
        m = (Y > e['min_y']) & (sgn * X > e['min_abs_x']) & (Z < e['max_z']) & (lum < e['max_lum'])
        # the ear is a small solid part: take the whole connected blob near the dark texels
        sel = np.where(m)[0]
        if len(sel):
            from scipy.spatial import cKDTree
            tree = cKDTree(P[sel])
            cand = np.where((Y > e['min_y'] - 0.04) & (sgn * X > e['min_abs_x'] - 0.03) & (Z < e['max_z'] + 0.03))[0]
            d, _ = tree.query(P[cand])
            near = cand[d < 0.02]
            for i in near:
                w = 1.0 if (lum[i] < e['max_lum']) else 0.6
                put(i, b, w, head)
        print(f'rig: EAR_{side}: {len(sel)} vertices')

    # jaw
    jw = cfg.get('jaw', {'mouth_y': 0.84, 'chin_y': 0.66, 'min_z': 0.25, 'max_abs_x': 0.33, 'blend': 0.05,
                         'pivot': [0.0, 0.86, 0.12]})
    b = add_bone('JAW', 'HEAD', jw['pivot'])
    my, bl = jw['mouth_y'], jw['blend']
    n = 0
    for i in range(len(P)):
        if Y[i] > my or Y[i] < jw['chin_y'] or Z[i] < jw['min_z'] or abs(X[i]) > jw['max_abs_x'] or white[i]:
            continue
        if b0[i] != head and b1[i] != head:
            continue
        w = min(1.0, (my - Y[i]) / bl)
        w *= min(1.0, (jw['max_abs_x'] - abs(X[i])) / 0.06)       # soft at the cheeks
        put(i, b, w, head)
        n += 1
    print(f'rig: JAW: {n} vertices')

    if 'HEAD_END' in idx:
        k = idx.pop('HEAD_END')
        name[k] = 'CURL'
        idx['CURL'] = k
    return keep


def _is_desc(node, anc, parent):
    while node >= 0:
        if node == anc:
            return True
        node = parent[node]
    return False


if __name__ == '__main__':
    main()
