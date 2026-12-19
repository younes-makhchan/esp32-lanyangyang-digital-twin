#!/usr/bin/env python3
"""
His voice for the app's cake story (CakeStory.kt). Two voices, every line kept in models/story/:
  edge (default, the user's choice 2026-12-19): the free Microsoft Edge voice (edge-tts), edge_NN.pcm
  eleven: his own ElevenLabs voice (model v3), NN.pcm, made ONCE with the user's OK. A line that is already
          there is never asked again (ElevenLabs costs credits): never delete these, never add lines
          without asking the user.

    venv/bin/python scripts/story_voice.py [--voice edge|eleven]

Builds sheep-app/app/src/main/res/raw/ (16-bit mono 24 kHz, silence trimmed, loudness-normalised):
    story_1..3.pcm   cake mode opens: three lines one after another
    story_cake.pcm   from the moment the cake is sent (the board's act_cake_story, timed by the times this
                     script writes to src/character/cake_story.h); prints where each line landed.
"""
import argparse, asyncio, json, os, re, subprocess, tempfile, urllib.request

import numpy as np

RATE = 24000
CACHE = 'models/story'
OUT = 'sheep-app/app/src/main/res/raw'
VOICE = 'ihJpz7xKV49kK5AiXNy9'      # the agent's voice (conversation_config.tts.voice_id)
MODEL = 'eleven_v3'

LINES = {                           # name: text (v3 audio tags in [ ])
    '01': '[cheerfully] 今天天气真好呀！啦啦啦～',
    '02': '[sighs] 哎呀……我的肚子咕咕叫了……好饿呀……',
    '03': '[dreamy] 要是天上掉下来一块青草蛋糕就好了……',
    '04': '[excited] 哇！真的掉下来啦！',
    '05': '[happily] 谢谢你！',
    '06': '[excited] 我开动啦！',
    '07': '啊————呜！',
    '08': '[chewing] 哈姆哈姆哈姆……',
    '09': '啊呜！',
    '10': '[chewing] 吧唧吧唧……',
    '11': '[gulps] 咕噜！',
    '12': '[laughs] 嗯……太好吃啦！我好开心呀！',
}

EDGE_VOICE = 'zh-CN-YunxiaNeural'   # a little boy, a bit higher and quicker: more cartoon
EDGE_PITCH, EDGE_RATE = '+20Hz', '+5%'
EDGE_LINES = {
    '01': '今天天气真好呀！啦啦啦～',
    '02': '哎呀……我的肚子咕咕叫了……好饿呀……',
    '03': '要是天上掉下来一块青草蛋糕就好了……',
    '04': '哇！青草蛋糕！真的是给我的吗？',
    '05': '谢谢你！',
    '12': '嗯……太好吃啦！我好开心呀！',
}

TEMPO = {'eleven': 1.15, 'edge': 1.0}   # ElevenLabs is slow: a little quicker (still natural)
CHEW_MAX = 1.8                      # munching sounds are cut to this (s)
GAP_MAX = 0.18                      # pauses inside a line longer than this are cut down to it (s)
TIMES_H = 'src/character/cake_story.h'
TIMES_KT = 'sheep-app/app/src/main/java/com/charactertwin/sheep/CakeStoryTimes.kt'

def key():
    src = open('include/secrets.h').read()
    return re.search(r'ELEVENLABS_API_KEY\s+"([^"]+)"', src).group(1)


def fetch(name, text):
    path = f'{CACHE}/{name}.pcm'
    if os.path.exists(path):
        return path
    body = json.dumps({'text': text, 'model_id': MODEL,
                       'voice_settings': {'stability': 0.5, 'similarity_boost': 0.8}}).encode()
    r = urllib.request.Request(f'https://api.elevenlabs.io/v1/text-to-speech/{VOICE}?output_format=pcm_{RATE}',
                               data=body, headers={'xi-api-key': key(), 'Content-Type': 'application/json'})
    data = urllib.request.urlopen(r, timeout=120).read()
    os.makedirs(CACHE, exist_ok=True)
    open(path, 'wb').write(data)
    print(f'made {name}: {text}')
    return path


def fetch_edge(name, text):
    path = f'{CACHE}/edge_{name}.pcm'
    if os.path.exists(path):
        return path
    import edge_tts
    with tempfile.NamedTemporaryFile(suffix='.mp3') as mp3:
        asyncio.run(edge_tts.Communicate(text, EDGE_VOICE, rate=EDGE_RATE, pitch=EDGE_PITCH).save(mp3.name))
        os.makedirs(CACHE, exist_ok=True)
        subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', mp3.name, '-ar', str(RATE), '-ac', '1', '-f', 's16le',
                        path], check=True)
    print(f'made edge {name}: {text}')
    return path


def clean(path, tempo):
    """Trim the silence at both ends, even out the loudness."""
    out = subprocess.run(['ffmpeg', '-v', 'error', '-f', 's16le', '-ar', str(RATE), '-ac', '1', '-i', path, '-af',
                          'silenceremove=start_periods=1:start_threshold=-45dB,areverse,'
                          'silenceremove=start_periods=1:start_threshold=-45dB,areverse,loudnorm=I=-16,'
                          f'atempo={tempo}',
                          '-ar', str(RATE), '-ac', '1', '-f', 's16le', '-'], check=True, capture_output=True).stdout
    return np.frombuffer(out, np.int16)


def parts(x):
    """Where it sounds: [(start, end)] in s (20 ms steps, gaps under 0.15 s joined)."""
    w = RATE // 50
    n = len(x) // w
    e = np.sqrt((x[:n * w].astype(np.float64).reshape(n, w) ** 2).mean(1))
    on = e > e.max() * 0.06
    segs, st = [], None
    for i, v in enumerate(list(on) + [False]):
        if v and st is None:
            st = i
        if not v and st is not None:
            segs.append([st * 0.02, i * 0.02]); st = None
    out = []
    for a, b in segs:
        if out and a - out[-1][1] < 0.15:
            out[-1][1] = b
        else:
            out.append([a, b])
    return out


def squeeze(x):
    """Cut the long pauses inside a line down to GAP_MAX."""
    segs = parts(x)
    keep, last = [], 0
    for i, (a, b) in enumerate(segs):
        if i and a - last > GAP_MAX:
            keep.append(x[int(last * RATE):int((last + GAP_MAX) * RATE)])
        elif i:
            keep.append(x[int(last * RATE):int(a * RATE)])
        keep.append(x[int(a * RATE):int(b * RATE)])
        last = b
    return np.concatenate(keep) if keep else x


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--voice', choices=['edge', 'eleven'], default='edge')
    voice = ap.parse_args().voice
    global LINES
    if voice == 'edge':
        LINES = EDGE_LINES
        pcm = {n: squeeze(clean(fetch_edge(n, t), TEMPO[voice])) for n, t in LINES.items()}
    else:
        pcm = {n: squeeze(clean(fetch(n, t), TEMPO[voice])) for n, t in LINES.items()}
    for n in [n for n in ('08', '10') if n in pcm]:                                       # munching: not longer than CHEW_MAX, faded out
        x = pcm[n][:int(CHEW_MAX * RATE)].astype(np.float64)
        f = int(0.25 * RATE)
        if len(x) > f:
            x[-f:] *= np.linspace(1, 0, f)
        pcm[n] = x.astype(np.int16)
    dur = {n: len(x) / RATE for n, x in pcm.items()}
    os.makedirs(OUT, exist_ok=True)
    for i, n in enumerate(['01', '02', '03'], 1):
        pcm[n].tofile(f'{OUT}/story_{i}.pcm')
        print(f'story_{i}: {dur[n]:.1f} s  {LINES[n]}')

    # the story cake scene, built around his voice (times in s after the cake is sent; caught at 0.85)
    # 5 lines (2026-12-19): lines 4 + 5 ("哇！真的掉下来啦！" "谢谢你！") when he catches it, he eats quietly
    # (chewing), line 12 ("嗯……太好吃啦！") while he licks. Lines 06-11 (eating sounds) are kept, not used.
    at = {}
    at['04'] = 0.75                                              # caught: excited
    happy = at['05'] = max(at['04'] + dur['04'] + 0.05, 2.0)     # happy: "谢谢你！"
    exc2 = max(at['05'] + dur['05'] + 0.05, happy + 0.9)         # excited again (bounces)
    mouth = exc2 + 0.65                                          # the cake goes up to his mouth (0.4 s)
    b1 = mouth + 0.6                                             # three bites, chewing
    b2 = b1 + 0.65
    b3 = b2 + 0.7                                                # the gulp
    lick = b3 + 0.35                                             # licks his lips, a heart
    end = lick + 0.9                                             # the scene ends: laughing
    at['12'] = lick + 0.2                                        # "嗯……太好吃啦！" while he licks

    track = np.zeros(int(RATE * (at['12'] + dur['12'] + 0.2)), np.float64)
    for n, t in at.items():
        i = int(t * RATE)
        track[i:i + len(pcm[n])] += pcm[n]
    np.clip(track, -32768, 32767).astype(np.int16).tofile(f'{OUT}/story_cake.pcm')
    print('story_cake (s after the cake is sent):')
    for n, t in sorted(at.items(), key=lambda kv: kv[1]):
        print(f'  {t:5.2f} - {t + dur[n]:5.2f}  {LINES[n]}')
    times = dict(HAPPY=happy, EXC2=exc2, MOUTH=mouth, B1=b1, B2=b2, B3=b3, LICK=lick, END=end)
    print('  board:', ', '.join(f'{k} {v:.2f}' for k, v in times.items()))
    with open(TIMES_H, 'w') as f:
        f.write('/* Made by scripts/story_voice.py: the story cake scene (act_cake_story in clips.c) timed to his\n'
                ' * voice (res/raw/story_cake.pcm in the app). Seconds after the cake is sent; caught at 0.85. */\n'
                '#pragma once\n')
        for k, v in times.items():
            f.write(f'#define CS_{k} {v:.2f}f\n')
    with open(TIMES_KT, 'w') as f:
        f.write('package com.charactertwin.sheep\n\n'
                '/** Made by scripts/story_voice.py: when the story cake scene on the board ends (he laughs). */\n'
                f'object CakeStoryTimes {{\n    const val END_MS = {int(end * 1000)}L\n}}\n')

if __name__ == '__main__':
    main()
