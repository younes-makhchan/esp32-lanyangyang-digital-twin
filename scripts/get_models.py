#!/usr/bin/env python3
"""
Download what is too big for git, from its official place (works on Windows and Linux):

    python scripts/get_models.py            the speech model (FAST TURN, the window's live words), 134 MB,
                                            from the sherpa-onnx releases -> android/models/asr/<name>/
    python scripts/get_models.py --phone    ... and copy it to the phone (adb; the app must have been
                                            opened once), where LocalEars.kt looks for it

Everything else (3D models, converted models, voice lines, the sherpa .aar) is in git.
"""
import argparse, os, shutil, subprocess, sys, tarfile, urllib.request

NAME = 'sherpa-onnx-x-asr-480ms-streaming-zipformer-transducer-zh-en-punct-int8-2026-06-05'
URL = f'https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/{NAME}.tar.bz2'
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEST = os.path.join(ROOT, 'android', 'models', 'asr')
PHONE = '/sdcard/Android/data/com.charactertwin.sheep/files/asr'


def download():
    target = os.path.join(DEST, NAME)
    if os.path.isfile(os.path.join(target, 'tokens.txt')):
        print(f'already there: {target}')
        return target
    os.makedirs(DEST, exist_ok=True)
    tmp = os.path.join(DEST, NAME + '.tar.bz2')
    print(f'downloading {URL}')

    def show(blocks, size, total):
        if total > 0:
            print(f'\r  {min(100, blocks * size * 100 // total)} %', end='', flush=True)
    urllib.request.urlretrieve(URL, tmp, show)
    print('\nunpacking')
    with tarfile.open(tmp, 'r:bz2') as t:
        t.extractall(DEST, filter='data')
    os.remove(tmp)
    print(f'done: {target}')
    return target


def to_phone(src):
    adb = shutil.which('adb')
    if not adb:
        sys.exit('adb not found: add <Android SDK>/platform-tools to PATH')
    subprocess.run([adb, 'shell', 'mkdir', '-p', PHONE], check=True)
    for f in ('tokens.txt', 'encoder.int8.onnx', 'decoder.onnx', 'joiner.int8.onnx', 'bpe.model'):
        print(f'phone <- {f}')
        subprocess.run([adb, 'push', os.path.join(src, f), PHONE + '/' + f], check=True)
    print('done: the app finds it (Settings -> Fast turn)')


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--phone', action='store_true', help='also copy it to the phone with adb')
    a = ap.parse_args()
    src = download()
    if a.phone:
        to_phone(src)
