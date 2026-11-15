#!/usr/bin/env python3
"""Frames from ./preview -> a labelled GIF.   gif.py <frames_dir> <out.gif> [fps] [scale]"""
import os
import sys

from PIL import Image, ImageDraw

d = sys.argv[1]
out = sys.argv[2]
fps = int(sys.argv[3]) if len(sys.argv) > 3 else 20
scale = int(sys.argv[4]) if len(sys.argv) > 4 else 2

labels = {}
with open(os.path.join(d, 'log.txt')) as f:
    for line in f:
        parts = line.rstrip('\n').split(' ', 2)
        if len(parts) < 3:
            continue
        fr, t, rest = int(parts[0]), parts[1], parts[2]
        desc, ov, nums = (rest.split('|') + ['', ''])[:3]
        labels[fr] = (t, desc, ov, nums)

frames = []
names = sorted(n for n in os.listdir(d) if n.endswith('.ppm'))
for n in names:
    fr = int(n[1:6])
    im = Image.open(os.path.join(d, n)).convert('RGB')
    if scale != 1:
        im = im.resize((im.width * scale, im.height * scale), Image.NEAREST)
    t, desc, ov, nums = labels.get(fr, ('', '', '', ''))
    draw = ImageDraw.Draw(im)
    draw.rectangle([0, 0, im.width, 14], fill=(20, 20, 30))
    draw.text((4, 2), f'{t}s  {desc}', fill=(230, 230, 240))
    if ov:
        draw.text((im.width - 60, 2), ov, fill=(255, 220, 80))
    draw.text((4, im.height - 12), nums, fill=(120, 130, 150))
    frames.append(im.quantize(colors=128, method=Image.MEDIANCUT))

frames[0].save(out, save_all=True, append_images=frames[1:], duration=int(1000 / fps), loop=0, optimize=False)
print(f'{len(frames)} frames -> {out}')
