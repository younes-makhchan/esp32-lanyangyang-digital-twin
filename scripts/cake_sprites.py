#!/usr/bin/env python3
"""
The grass cake for the phone's cake mode: models/dangao.glb (Meshy) -> a sheet of pictures of it turning,
sheep-app/app/src/main/res/drawable-nodpi/cake_sheet.webp (COLS x ROWS frames, transparent, seen a bit
from above). CakeMode.kt picks the frame by how far it has turned while sliding.

    venv/bin/python scripts/cake_sprites.py models/dangao.glb

A small software renderer (numpy): textured triangles, z-buffer, soft light, 2x supersampling.
"""
import argparse, io, os, sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(__file__))
from glb_to_model import load_glb          # noqa: E402


def rot(yaw, pitch):
    cy, sy, cp, sp = np.cos(yaw), np.sin(yaw), np.cos(pitch), np.sin(pitch)
    ry = np.array([[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]])
    rx = np.array([[1, 0, 0], [0, cp, -sp], [0, sp, cp]])
    return rx @ ry


def render(P, N, UV, F, tex, yaw, pitch, size, ss=2):
    S = size * ss
    R = rot(yaw, pitch)
    p = P @ R.T
    n = N @ R.T
    scale = S * 0.48 / np.linalg.norm(P, axis=1).max()   # fits at every angle, the same for all: never pumps
    x = S / 2 + p[:, 0] * scale
    y = S / 2 - p[:, 1] * scale
    z = p[:, 2]                                   # toward the viewer = bigger
    light = np.array([-0.4, 0.75, 0.55]); light /= np.linalg.norm(light)
    shade = 0.55 + 0.55 * np.clip(n @ light, 0, 1)
    th, tw = tex.shape[:2]
    col = np.zeros((S, S, 3)); alpha = np.zeros((S, S)); zb = np.full((S, S), -1e9)
    for a, b, c in F:
        xs, ys = x[[a, b, c]], y[[a, b, c]]
        x0, x1 = int(max(0, np.floor(xs.min()))), int(min(S - 1, np.ceil(xs.max())))
        y0, y1 = int(max(0, np.floor(ys.min()))), int(min(S - 1, np.ceil(ys.max())))
        if x0 > x1 or y0 > y1:
            continue
        d = (xs[1] - xs[0]) * (ys[2] - ys[0]) - (xs[2] - xs[0]) * (ys[1] - ys[0])
        if abs(d) < 1e-9:
            continue
        gx, gy = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
        w1 = ((gx - xs[0]) * (ys[2] - ys[0]) - (xs[2] - xs[0]) * (gy - ys[0])) / d
        w2 = ((xs[1] - xs[0]) * (gy - ys[0]) - (gx - xs[0]) * (ys[1] - ys[0])) / d
        w0 = 1 - w1 - w2
        m = (w0 >= 0) & (w1 >= 0) & (w2 >= 0)
        if not m.any():
            continue
        zz = w0 * z[a] + w1 * z[b] + w2 * z[c]
        sub = zb[y0:y1 + 1, x0:x1 + 1]
        m &= zz > sub
        if not m.any():
            continue
        u = w0 * UV[a, 0] + w1 * UV[b, 0] + w2 * UV[c, 0]
        v = w0 * UV[a, 1] + w1 * UV[b, 1] + w2 * UV[c, 1]
        tx = np.clip((u % 1) * tw, 0, tw - 1).astype(int)
        ty = np.clip((v % 1) * th, 0, th - 1).astype(int)
        sh = w0 * shade[a] + w1 * shade[b] + w2 * shade[c]
        rgb = tex[ty, tx] * sh[..., None]
        sub[m] = zz[m]
        col[y0:y1 + 1, x0:x1 + 1][m] = rgb[m]
        alpha[y0:y1 + 1, x0:x1 + 1][m] = 1
    img = np.dstack([np.clip(col, 0, 1) * alpha[..., None], alpha])          # premultiplied, to shrink
    img = img.reshape(size, ss, size, ss, 4).mean((1, 3))
    a = img[..., 3:4]
    rgb = np.where(a > 0, img[..., :3] / np.maximum(a, 1e-6), 0)
    return Image.fromarray((np.dstack([rgb, a]) * 255).round().astype(np.uint8), 'RGBA')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('glb')
    ap.add_argument('--frames', type=int, default=24)
    ap.add_argument('--cols', type=int, default=6)
    ap.add_argument('--size', type=int, default=320)
    ap.add_argument('--pitch', type=float, default=28, help='degrees: seen from a bit above')
    ap.add_argument('--out', default='sheep-app/app/src/main/res/drawable-nodpi/cake_sheet.webp')
    a = ap.parse_args()

    j, view, acc = load_glb(a.glb)
    prim = j['meshes'][0]['primitives'][0]
    P = acc(prim['attributes']['POSITION']).astype(np.float64)
    N = acc(prim['attributes']['NORMAL']).astype(np.float64)
    UV = acc(prim['attributes']['TEXCOORD_0']).astype(np.float64)
    F = acc(prim['indices']).reshape(-1, 3).astype(np.int64)
    P -= (P.min(0) + P.max(0)) / 2
    mat = j['materials'][prim.get('material', 0)]
    ti = mat['pbrMetallicRoughness']['baseColorTexture']['index']
    img = j['images'][j['textures'][ti]['source']]
    tex = np.asarray(Image.open(io.BytesIO(view(img['bufferView']))).convert('RGB'), np.float64) / 255

    rows = (a.frames + a.cols - 1) // a.cols
    sheet = Image.new('RGBA', (a.cols * a.size, rows * a.size), (0, 0, 0, 0))
    for k in range(a.frames):
        fr = render(P, N, UV, F, tex, 2 * np.pi * k / a.frames, np.radians(a.pitch), a.size)
        sheet.paste(fr, ((k % a.cols) * a.size, (k // a.cols) * a.size))
        print(f'frame {k + 1}/{a.frames}', end='\r', flush=True)
    os.makedirs(os.path.dirname(a.out), exist_ok=True)
    sheet.save(a.out, 'WEBP', quality=88, method=6)
    print(f'\n{a.out}: {a.frames} frames of {a.size}px, {os.path.getsize(a.out) // 1024} KB')


if __name__ == '__main__':
    main()
