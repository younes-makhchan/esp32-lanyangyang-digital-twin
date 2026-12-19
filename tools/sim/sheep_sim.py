#!/usr/bin/env python3
"""
懒羊羊 on the laptop: the board's character + renderer (tools/preview/libsheep.so) live in a window,
talking with you through the laptop's microphone and speakers. For testing without the board.

    venv/bin/python tools/sim/sheep_sim.py                     # the real ElevenLabs agent (costs credits)
    venv/bin/python tools/sim/sheep_sim.py --brain local       # Ollama qwen2.5:3b (free, offline, slow)

Keys: SPACE start / stop talking with him, ENTER type a message instead of speaking (ENTER again sends),
      C a cake falls from the sky, LEFT / RIGHT turn him, ESC quit.
Mouse: drag him to turn him (left-right) and tilt the view (up-down), wheel zooms. The buttons on the right
play every state (the agent's one list) and conversation phase, a T-pose, camera views and a test line.

Free brain (local): sherpa-onnx hears you (android/models/asr), the model answers with the same
prompt as the ElevenLabs agent (state tags like [happy]: sheep-app/system_prompt.md), and the
free Microsoft Edge voice speaks. Keys come from include/secrets.h (ELEVENLABS_*).
Use headphones, or he hears himself: the mic is muted while he talks.
"""
import argparse, asyncio, base64, ctypes, functools, glob, json, os, queue, re, subprocess, threading, time
import socket, urllib.request, urllib.error, wave

import numpy as np

# IPv4 first: on a network where IPv6 is broken, Python waits for each IPv6 try to time out (curl does not)
_getaddrinfo = socket.getaddrinfo
socket.getaddrinfo = lambda *a, **k: sorted(_getaddrinfo(*a, **k), key=lambda r: r[0] != socket.AF_INET)

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
RATE = 16000
W = H = 240

LOUD_SCALE = 5                            # rms -> mouth 0..1, as chunk_loudness() in src/voice.cpp
CAKE_NOTE = ("（小朋友刚刚按了按钮，一块青草蛋糕从天上掉下来，你接住了，正在大口吃。"   # as AgentChat.kt
             "用懒羊羊的样子很兴奋地说一两句短短的话，谢谢小朋友。）")
SILENT_END_S = 20


def log(*a):
    print(time.strftime('%H:%M:%S'), *a, flush=True)


def secret(name):
    try:
        m = re.search(r'#define\s+%s\s+"([^"]*)"' % name, open(os.path.join(ROOT, 'include', 'secrets.h')).read())
        return m.group(1) if m else ''
    except OSError:
        return ''


@functools.cache
def agent_md():
    return open(os.path.join(ROOT, 'sheep-app', 'agent_prompt.md'), encoding='utf-8').read()


@functools.cache
def system_prompt():
    """The agent's system prompt (sheep-app/system_prompt.md, pasted whole into the ElevenLabs dashboard)."""
    return open(os.path.join(ROOT, 'sheep-app', 'system_prompt.md'), encoding='utf-8').read().strip()


def md_block(title):
    """The first ``` block after '## <title>' in sheep-app/agent_prompt.md."""
    return agent_md().split('## ' + title)[1].split('```')[1].strip()


def md_tools():
    """The tools exactly as the ElevenLabs agent has them (agent_prompt.md "Tool definitions")."""
    decls = []
    for block in (agent_md().split('## Tool definitions') + [''])[1].split('\n## ')[0].split('\n### ')[1:]:
        name, body = block.split('\n', 1)
        d = {"name": name.strip(), "description": re.search(r'- Description: `([^`]*)`', body).group(1)}
        props, req = {}, []
        for p, text in re.findall(r'^- `(\w+)`: (.*?)(?=^- |\Z)', body, re.S | re.M):
            prop = {"type": "integer" if 'integer' in text else "string",
                    "description": re.search(r'Description: `([^`]*)`', text).group(1)}
            enum = re.search(r'enum `([^`]*)`', text)
            if enum:
                prop["enum"] = [v.strip() for v in enum.group(1).split(',')]
            props[p] = prop
            if 'required' in text:
                req.append(p)
        if props:
            d["parameters"] = {"type": "object", "properties": props, "required": req}
        decls.append(d)
    return decls


TOOL_DECLS = md_tools()
FIRST_MESSAGE = md_block('First message')
# His states: the twelve tags the prompt lets him write ("# 样子标签": one line "- [calm] ..." each)
STATES = re.findall(r'^- \[(\w+)\]', system_prompt().split('# 样子标签')[1].split('\n## ')[0], re.M)
CAKE_TAG = 'cake'                         # not a state: a cake the child gave in words falls after his reply (AgentChat)
CAKE_GIVEN_NOTE = "（小朋友给你的青草蛋糕从天上掉下来了，你接住了，正在大口吃。你已经说过谢谢了，不用再说。）"
SPEAK_CPS = 4.5                           # his speed, characters a second: when he reaches a tag


def read_tags(text):
    """Expressive mode: his text holds tags ([happy], [laughs]...). Returns the text without them (to show)
    and the states in it as (seconds into his speech, state), by the characters spoken before each tag.
    The app's AgentChat.readTags does the same (TagsTest)."""
    clean, plan, n = [], [], 0
    for part in re.split(r'(\[[a-zA-Z_ -]+\])', text):
        if part.startswith('[') and part.endswith(']'):
            tag = part[1:-1].strip().lower()
            if tag in STATES or tag == CAKE_TAG:
                plan.append((n / SPEAK_CPS, tag))
            continue
        clean.append(part)
        n += len(re.sub(r'\s', '', part))
    return re.sub(r' {2,}', ' ', ' '.join(p.strip() for p in clean if p.strip())), plan
# GESTURES (do_action) are off since 2026-12-13: feelings move his body


# ------------------------------------------------------------------ the sheep (same C code as the board)

class Sheep:
    def __init__(self):
        lib_path = os.path.join(ROOT, 'tools', 'preview', 'libsheep.so')
        subprocess.run(['make', '-s', 'lib'], cwd=os.path.dirname(lib_path), check=True)
        self.lib = ctypes.CDLL(lib_path)
        self.lib.sim_step.restype = ctypes.c_char_p
        self.lib.sim_step.argtypes = [ctypes.c_float, ctypes.c_float, ctypes.c_float, ctypes.c_void_p]
        self.lib.sim_event.argtypes = [ctypes.c_char_p]
        self.lib.sim_poll_event.restype = ctypes.c_char_p
        self.lib.sim_alone_deeds.restype = ctypes.c_char_p
        self.lib.sim_drives.argtypes = [ctypes.c_void_p, ctypes.c_int]
        self.lib.sim_names.restype = ctypes.c_char_p
        if not self.lib.sim_init():
            raise SystemExit('model build failed')
        self.rgb = np.zeros((H, W, 3), np.uint8)
        self.events = queue.Queue()          # from any thread; run on the main thread
        self.desc = ''
        self.drives_buf = (ctypes.c_float * 8)()

    def names(self, kind):
        """0 phases (ch_state_t), 1 emotions, 2 actions, 3 reactions, 4 states (the agent's list): as the core names them."""
        return self.lib.sim_names(kind).decode().split(',')

    def send(self, ev):
        self.events.put(ev)

    def step(self, dt, t, yaw):
        while not self.events.empty():
            self.lib.sim_event(self.events.get().encode())
        self.desc = self.lib.sim_step(dt, t, yaw, self.rgb.ctypes.data).decode()
        while (e := self.lib.sim_poll_event()):
            log('[sheep]', e.decode())

    def context(self):
        """How he feels now, for the brain: the app's Mind.describe(), same words and thresholds."""
        did = [d for d in self.lib.sim_alone_deeds().decode().split(',') if d]
        n = self.lib.sim_drives(self.drives_buf, len(self.drives_buf))
        sleepy, hungry, bored, fear, joy = list(self.drives_buf)[:n][:5]   # ch_drive_t order
        p = []
        if sleepy > 0.8: p.append("有点困")          # softly: the word "困" made him sleepy all chat long (as Mind.kt)
        if hungry > 0.75: p.append("饿坏了，满脑子都是青草蛋糕")
        elif hungry > 0.5: p.append("肚子饿了")
        elif hungry > 0.3: p.append("有点馋")
        if fear > 0.5: p.append("还有点害怕")
        elif fear > 0.2: p.append("刚才吓了一跳")
        if bored > 0.6: p.append("刚才一个人待着好无聊，很高兴有人来")
        if joy > 0.6: p.append("心情特别好")
        elif joy > 0.35: p.append("心情不错")
        now = time.localtime()
        return (f"【你现在的状态】现在是{now.tm_hour}点{now.tm_min}分。你{'，'.join(p) or '精神还行'}。"
                "这只是背景，不用每句都提：主要好好回答小朋友说的话；困只在小朋友问起、说晚安的时候才说，不要每句都说困。"
                + deeds(did))


# ------------------------------------------------------------------ microphone and speaker (ALSA command line tools)

class Mic:
    """arecord, 100 ms chunks of 16 kHz PCM to on_chunk (int16 array)."""
    def __init__(self, on_chunk):
        self.on_chunk = on_chunk
        self.p = subprocess.Popen(['arecord', '-q', '-t', 'raw', '-f', 'S16_LE', '-r', str(RATE), '-c', '1'],
                                  stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        threading.Thread(target=self._run, daemon=True).start()

    def _run(self):
        n = RATE // 10 * 2
        while True:
            b = self.p.stdout.read(n)
            if not b:
                log('[mic] stopped'); return
            self.on_chunk(np.frombuffer(b, np.int16))

    def close(self):
        self.p.kill()


class Tape:
    """Records one conversation as sound: the child's microphone and his voice, mixed on one timeline
    (each piece at the moment it was heard), saved as a WAV next to the conversation's text."""
    def __init__(self):
        self.lock = threading.Lock()
        self.path, self.t0, self.parts = None, 0.0, []

    def start(self, path):
        with self.lock:
            self.path, self.t0, self.parts = path, time.time(), []

    def add(self, pcm, t):
        """int16 sound that was heard from time t (seconds, time.time())."""
        with self.lock:
            if self.path and len(pcm):
                self.parts.append((max(0, int((t - self.t0) * RATE)), pcm.copy()))

    def stop(self):
        with self.lock:
            path, parts, self.path, self.parts = self.path, self.parts, None, []
        if not path or not parts:
            return
        n = max(at + len(p) for at, p in parts)
        mix = np.zeros(n, np.int32)
        for at, p in parts:
            mix[at:at + len(p)] += p
        with wave.open(path, 'wb') as w:
            w.setnchannels(1); w.setsampwidth(2); w.setframerate(RATE)
            w.writeframes(np.clip(mix, -32768, 32767).astype(np.int16).tobytes())
        log('[tape] saved', os.path.relpath(path, ROOT), f'{n / RATE:.0f}s')


class Film:
    """Records one conversation as a video of the sheep (240x240, 30 fps, what the board shows), started
    with the Tape so they line up; at the end the Tape's sound is put in: conversations/<name>.mp4."""
    FPS = 30

    def __init__(self):
        self.p, self.n, self.t0, self.tmp = None, 0, 0.0, None
        self.saving = None                   # the thread putting the sound in (waited for at exit)

    def start(self, path):
        self.stop(None)
        self.tmp, self.final, self.t0, self.n = path + '.video.mp4', path, time.time(), 0
        self.p = subprocess.Popen(['ffmpeg', '-loglevel', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'rgb24',
                                   '-s', f'{W}x{H}', '-r', str(self.FPS), '-i', '-', '-c:v', 'libx264',
                                   '-preset', 'ultrafast', '-pix_fmt', 'yuv420p', self.tmp],
                                  stdin=subprocess.PIPE)

    def frame(self, rgb):
        """The window's latest frame; written as often as the clock says (the video keeps real time)."""
        if not self.p:
            return
        due = int((time.time() - self.t0) * self.FPS) + 1
        try:
            while self.n < due:
                self.p.stdin.write(rgb.tobytes()); self.n += 1
        except Exception:
            self.p = None

    def stop(self, wav):
        p, self.p = self.p, None
        if not p:
            return
        try: p.stdin.close()
        except Exception: pass
        tmp, final = self.tmp, self.final

        def mux():
            p.wait()
            if wav and os.path.exists(wav):
                subprocess.run(['ffmpeg', '-loglevel', 'error', '-y', '-i', tmp, '-i', wav, '-c:v', 'copy',
                                '-c:a', 'aac', final])
                os.remove(tmp)
            else:
                os.replace(tmp, final)
            log('[film] saved', os.path.relpath(final, ROOT))
        self.saving = threading.Thread(target=mux, daemon=True)
        self.saving.start()


class Speaker:
    """aplay, fed in real time in 40 ms chunks so we know what is playing now (for the mouth)."""
    LATENCY = 0.08                           # aplay's buffer: the mouth waits this long

    def __init__(self):
        self.p = subprocess.Popen(['aplay', '-q', '-t', 'raw', '-f', 'S16_LE', '-r', str(RATE), '-c', '1',
                                   '--buffer-time=80000'], stdin=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.q = queue.Queue()
        self.lock = threading.Lock()
        self.marks = []                      # (time it is heard, loudness)
        self.on_play = None                  # (pcm, time it is heard): the conversation recording
        self.busy_until = 0.0
        self.epoch = 0
        threading.Thread(target=self._run, daemon=True).start()

    def play(self, pcm):
        """int16 array; queued after what is already playing."""
        self.q.put((self.epoch, pcm))

    def stop(self):
        self.epoch += 1
        with self.lock:
            self.marks.clear()
        self.busy_until = 0

    def playing(self):
        return not self.q.empty() or time.time() < self.busy_until

    def loudness(self):
        now = time.time()
        with self.lock:
            while len(self.marks) > 1 and self.marks[1][0] <= now:
                self.marks.pop(0)
            if self.marks and self.marks[0][0] <= now < self.marks[0][0] + 0.06:
                return self.marks[0][1]
        return 0.0

    def _run(self):
        chunk = RATE // 25                   # 40 ms
        silence = np.zeros(chunk, np.int16).tobytes()
        t_next = time.time()
        while True:
            try:
                ep, pcm = self.q.get(timeout=0.04)
            except queue.Empty:
                self.p.stdin.write(silence); self.p.stdin.flush()   # keep aplay fed (blocks when its buffer is full)
                t_next = time.time()
                continue
            for i in range(0, len(pcm), chunk):
                if ep != self.epoch:
                    break
                c = pcm[i:i + chunk]
                rms = float(np.sqrt(np.mean((c.astype(np.float32) / 32768) ** 2))) if len(c) else 0
                now = time.time()
                t_next = max(t_next, now)
                with self.lock:
                    self.marks.append((t_next + self.LATENCY, min(1.0, rms * LOUD_SCALE)))
                self.busy_until = t_next + len(c) / RATE + self.LATENCY
                if self.on_play:
                    self.on_play(c, t_next + self.LATENCY)      # the conversation recording
                self.p.stdin.write(c.tobytes()); self.p.stdin.flush()
                t_next += len(c) / RATE
                d = t_next - time.time() - 0.04          # stay ~40 ms ahead of what is heard
                if d > 0:
                    time.sleep(d)


# ------------------------------------------------------------------ ears (sherpa-onnx, offline) and voice (Edge, free)

class Ears:
    def __init__(self, model_dir, silence=0.9):
        import sherpa_onnx
        d = model_dir
        self.model_dir = model_dir
        self.r = sherpa_onnx.OnlineRecognizer.from_transducer(
            tokens=f"{d}/tokens.txt", encoder=f"{d}/encoder.int8.onnx", decoder=f"{d}/decoder.onnx",
            joiner=f"{d}/joiner.int8.onnx", num_threads=2, sample_rate=RATE, feature_dim=80,
            decoding_method="greedy_search", modeling_unit="bpe", bpe_vocab=f"{d}/bpe.model",
            enable_endpoint_detection=True, rule1_min_trailing_silence=2.4,
            rule2_min_trailing_silence=silence, rule3_min_utterance_length=20)
        self.s = self.r.create_stream()

    def reset(self):
        self.s = self.r.create_stream()

    def feed(self, pcm):
        """Returns (text so far, finished)."""
        self.s.accept_waveform(RATE, pcm.astype(np.float32) / 32768)
        while self.r.is_ready(self.s):
            self.r.decode_stream(self.s)
        text = self.r.get_result(self.s).strip()
        if self.r.is_endpoint(self.s):
            self.r.reset(self.s)
            return text, True
        return text, False


def tts(text, voice, rate, pitch):
    """Edge voice -> int16 PCM 16 kHz."""
    import edge_tts

    async def get():
        mp3 = bytearray()
        async for ch in edge_tts.Communicate(text, voice, rate=rate, pitch=pitch).stream():
            if ch["type"] == "audio":
                mp3 += ch["data"]
        return bytes(mp3)
    mp3 = asyncio.run(get())
    out = subprocess.run(['ffmpeg', '-loglevel', 'error', '-i', 'pipe:0', '-f', 's16le', '-ac', '1', '-ar', str(RATE),
                          'pipe:1'], input=mp3, capture_output=True).stdout
    return np.frombuffer(out, np.int16)


# ------------------------------------------------------------------ brains: text in -> tool calls + text out

class LocalBrain:
    """Ollama, answering in JSON with the same choices as the tools (small models call tools badly)."""
    def __init__(self, model):
        self.model = model

    def start(self, context):
        self.msgs = [{"role": "system", "content": system_prompt() + "\n\n" + context +
                      "\n用JSON回答：state 你的样子（上面的英文词之一），say 你说出口的话。"},
                     {"role": "assistant", "content": FIRST_MESSAGE}]

    def reply(self, text, on_tool):
        self.msgs.append({"role": "user", "content": text})
        fmt = {"type": "object", "properties": {
            "state": {"type": "string", "enum": STATES},
            "say": {"type": "string"}}, "required": ["state", "say"]}
        body = {"model": self.model, "stream": False, "keep_alive": "30m", "format": fmt, "messages": self.msgs}
        req = urllib.request.Request("http://localhost:11434/api/chat", data=json.dumps(body).encode(),
                                     headers={"Content-Type": "application/json"})
        j = json.loads(json.load(urllib.request.urlopen(req, timeout=300))["message"]["content"])
        self.msgs.append({"role": "assistant", "content": j.get("say", "")})
        on_tool("set_state", {"state": j.get("state")})
        return j.get("say", "")


# ------------------------------------------------------------------ the conversation (like the app's AgentChat)

# Body moves (clips in src/character/clips.c). ALONE: what he does by himself when nobody talks to him, by
# feeling (his drives; idle_scene() in character.c). BODY_MOVES come with the states and talking / listening.
# What he did by himself, told to the agent (the app's Mind.DEEDS: same words)
DEEDS = {
    'yawn': '打了个大哈欠（好困）',
    'stretch': '伸了个懒腰（好困）',
    'look-around': '东张西望（一个人好无聊）',
    'sigh': '叹了口气（一个人好无聊）',
    'scratch-head': '挠了挠头',
    'belly-rub': '揉了揉肚子（肚子饿了）',
    'lick': '舔了舔嘴巴（想吃好吃的）',
    'eat': '做白日梦，梦见在吃青草蛋糕（饿了）',
    'hum': '哼了一首小曲（心情好）',
    'shiver': '还在发抖（刚才吓到了）',
    'laugh': '想到好玩的事，自己偷偷笑了（心情好）',
    'snack': '自己找了一点点零食吃（太饿了）',
    'call-hungry': '揉着肚子喊"我好饿呀"（饿了）',
    'call-bored': '挥手叫小朋友来陪你玩（一个人好无聊）',
}


def deeds(did):
    words = [DEEDS[d] for d in did if d in DEEDS]
    if not words:
        return ''
    return '\n【你刚才一个人做的事】（最近的在前）：' + '、'.join(words) + '。小朋友问起来，就照实说你做了什么、为什么。'


ALONE = [('sleepy', ['yawn', 'stretch']), ('hungry', ['belly-rub', 'lick', 'eat']), ('bored', ['look-around', 'sigh']),
         ('fear', ['shiver']), ('joy', ['hum', 'laugh']), (None, ['scratch-head'])]
# Listening cues: what the child talks about -> a soft reaction while he listens (board ch_cue). The app's
# Mind.LISTEN_CUES, same words (ListenCuesTest). Order matters: the first match wins.
LISTEN_CUES = [
    ('scary', ['灰太狼', '大灰狼', '狼来了', '怪兽', '好怕', '害怕', '好黑', 'wolf', 'monster']),
    ('sad', ['难过', '伤心', '哭', '好疼', '受伤', '生病', '丢了', '不开心', 'sad']),
    ('food', ['蛋糕', '青草', '好吃', '零食', '饼干', '冰淇淋', '糖果', '巧克力', '吃饭', '饿', 'cake', 'candy']),
    ('funny', ['哈哈', '好笑', '笑话', 'funny']),
    ('happy', ['好玩', '开心', '高兴', '喜欢', '生日', '爱你', '你真棒', '好可爱', 'happy']),
    ('wow', ['真的', '好大', '第一次', '厉害', '哇', 'wow']),
    ('question', ['吗', '为什么', '怎么', '什么', '?', '？', 'why']),
]
CUE_GAP_S = 1.2


class Listener:
    """What the window sends while he listens: the child's voice level (the app's Ear) and the cues
    (the app's Mind.cueFor): one per kind per utterance, at most one every 1.2 s."""
    def __init__(self):
        self.floor_db, self.peak, self.last_sent, self.silent = 45.0, 0.0, 0.0, True
        self.fired, self.last_cue = set(), 0.0

    def new_utterance(self):
        self.fired.clear()

    def level(self, pcm, now):
        rms = float(np.sqrt(np.mean(pcm.astype(np.float64) ** 2))) if len(pcm) else 0
        db = 20 * np.log10(max(rms, 1.0))
        self.floor_db = db if db < self.floor_db else self.floor_db + 0.02
        self.peak = max(self.peak, min(1.0, max(0.0, (db - self.floor_db - 6) / 30)))
        if now - self.last_sent < 0.1:
            return None
        out, self.peak = self.peak, 0.0
        if out < 0.05:
            if self.silent:
                return None
            self.silent, self.last_sent = True, now
            return 0.0
        self.silent, self.last_sent = False, now
        return out

    def cue(self, partial, now):
        if now - self.last_cue < CUE_GAP_S:
            return None
        text = re.sub(r'\s', '', partial).lower()      # some speech-to-text writes 难 过 with spaces
        for cue, words in LISTEN_CUES:
            if cue not in self.fired and any(w.lower() in text for w in words):
                self.fired.add(cue)
                self.last_cue = now
                return cue
        return None


BODY_MOVES = ['cheer', 'jump', 'startle', 'cry', 'shy', 'stomp', 'hide', 'fist', 'plead', 'chin', 'nod', 'head-shake', 'wave']


class Chat:
    def __init__(self, sheep, speaker, args):
        self.sheep, self.speaker, self.args = sheep, speaker, args
        self.phase = 'idle'                  # idle connecting listening thinking speaking
        self.you = ''                        # what the child said / is saying
        self.ear = Listener()
        self.tape = Tape()
        self.film = Film()
        speaker.on_play = self.tape.add
        self.voice_end = self.words_t = self.heard_t = 0.0      # timing log: child stopped speaking, his words arrived
        self.cake_asked = False                     # [cake] in his reply: drop it when he has finished
        self.tag_plan, self.talk_t0 = [], 0.0  # his state tags still to come (seconds into his speech, state)
        self.him = ''                        # his last reply
        self.tools = ''
        self.note = 'SPACE: talk to him'
        self.session = 0                     # one conversation (ElevenLabs: one connection)
        self.turn = 0                        # one reply: a new one silences the old one's remaining sentences
        self.say_only = False                # a test line (button): no conversation after it
        self.last_heard = time.time()
        self.mute_until = 0.0
        self.ears = None
        self.ws = None
        self.reply_open = False
        self.drop_id = -1                    # ElevenLabs: audio of this reply id or older is not played (interrupted)
        self.audio_id = -1                   # the reply id of the last audio
        self.last_audio = 0.0
        self.you_live, self.live_last_t = '', 0.0      # your words as you speak (local ears), when they last changed
        # FAST TURN: the laptop decides when you have finished (after turn_silence s of quiet) and sends your
        # words as text; ElevenLabs then only thinks and speaks. Changed only when no conversation is on.
        self.fast_turn, self.turn_silence = False, 0.6
        self.live_ears = None
        if args.brain == 'elevenlabs' and getattr(args, 'live', True):   # local ears just to SHOW your words at once
            asr = getattr(args, 'asr', None) or (glob.glob(os.path.join(ROOT, 'android', 'models', 'asr', 'sherpa-onnx-*')) or [''])[0]
            if os.path.isdir(asr):
                try: self.live_ears = Ears(asr, silence=0.9)
                except Exception as e: log('[live] no local ears:', e)
        if args.brain == 'local':
            asr = args.asr or (glob.glob(os.path.join(ROOT, 'android', 'models', 'asr', 'sherpa-onnx-*')) or [''])[0]
            if not os.path.isdir(asr):
                raise SystemExit('speech model not found; give --asr <dir of the sherpa-onnx model>')
            self.ears = Ears(asr)
            self.brain = LocalBrain(args.model or 'qwen2.5:3b')

    # -------- what the brain asks his body to do
    def tool(self, name, a):
        self.tools = f"{name}({', '.join(str(v) for v in a.values())})"
        log('[tool]', self.tools)
        if name == 'set_state':
            st = str(a.get('state', '')).lower()
            if st not in STATES:
                return f"error: unknown state {st}"
            self.sheep.send(f"feel={st}")
            return "ok"
        if name == 'set_emotion':                    # an agent still set up with the old tool (the app's fromEmotion)
            e = str(a.get('emotion', '')).lower()
            strong = int(a.get('intensity') or 2) >= 3
            st = {'calm': 'calm', 'neutral': 'calm', 'happy': 'laughing' if strong else 'happy', 'excited': 'excited',
                  'sad': 'crying', 'scared': 'scared', 'angry': 'furious', 'smug': 'happy', 'proud': 'happy',
                  'shy': 'happy', 'sleepy': 'sleepy', 'hungry': 'hungry'}.get(e)
            if not st:
                return f"error: unknown emotion {e}"
            self.sheep.send(f"feel={st}")
            return "ok"
        # gestures are off (2026-12-13): feelings move his body. An agent that still has the tool: ok, nothing moves
        if name == 'do_action':
            return "ok"
        # if name == 'do_action':
        #     act = str(a.get('action', '')).lower()
        #     if act not in GESTURES:
        #         return f"error: unknown action {act}"
        #     self.sheep.send(f"req={act}")
        #     return "ok"
        if name == 'go_to_sleep':                    # he no longer sleeps (2026-12-13)
            return "ok"
        return f"error: unknown tool {name}"

    def set_phase(self, p):
        if p != 'listening' and self.phase == 'listening':
            self.sheep.send('ear=0')
        if p == 'speaking' and self.phase != 'speaking':
            self.talk_t0 = time.time()                 # his first sound: the tags count from here
        if p == 'listening':
            self.tag_plan = []
        self.phase = p
        self.sheep.send('state=' + {'idle': 'idle', 'connecting': 'think', 'listening': 'listen',
                                    'thinking': 'think', 'speaking': 'talk'}[p])

    # -------- keys
    def tap(self):
        if self.phase == 'idle':
            self.start()
        elif self.phase in ('speaking', 'thinking'):
            self.drop_id = max(self.drop_id, self.audio_id)   # the rest of that reply is not played
            self.interrupt_t = time.time()
            self.cake_asked = False                        # cut off: no cake
            self.reply_open = False
            self.speaker.stop()
            self.listen()
        else:
            self.end()

    def cake(self):
        self.sheep.send('cake')
        if self.phase == 'idle':
            return                                   # no conversation: he just catches and eats it
        if self.args.brain == 'elevenlabs':
            # listening: he answers at once; busy: he just knows (the app's AgentChat.cake)
            self.agent_say(CAKE_NOTE) if self.phase == 'listening' else self.agent_send(
                {"type": "contextual_update", "text": CAKE_NOTE})
        elif self.phase == 'listening':
            self.heard(CAKE_NOTE, show=False)

    def typed(self, text):
        if self.phase == 'idle':
            self.start(first=text)
        elif self.phase in ('listening', 'speaking', 'thinking'):
            if self.args.brain == 'elevenlabs':
                self.you = text
                self.agent_say(text)
            else:
                self.speaker.stop()
                self.heard(text)

    def set_fast_turn(self, on=None, silence=None):
        """FAST TURN on / off and the silence time: only when no conversation is on."""
        if self.phase != 'idle':
            self.note = 'end the conversation first (SPACE), then change FAST TURN'
            log('[turn] not while talking: end the conversation first')
            return
        if on is not None:
            self.fast_turn = on
        if silence is not None:
            self.turn_silence = silence
        if self.live_ears:                               # the ears' end-of-speech silence
            self.live_ears = Ears(self.live_ears.model_dir, silence=self.turn_silence if self.fast_turn else 0.9)
        self.note = f"FAST TURN {'on' if self.fast_turn else 'off'}, silence {self.turn_silence:g}s"
        log('[turn]', self.note)

    def agent_send(self, obj):
        ws = self.ws
        if ws:
            try: ws.send(json.dumps(obj))
            except Exception as e: log('[elevenlabs] send:', e)

    def turn_done(self, text):
        """FAST TURN: you finished (turn_silence s quiet): your words go to the agent now, as text."""
        if self.phase not in ('listening', 'thinking', 'speaking'):
            return
        if self.phase == 'speaking':
            self.interrupt_local()
        self.you = text
        self.record('You', text)
        log(f'[you] {text}   (fast turn: sent {self.turn_silence:g}s after your last word)')
        self.voice_end, self.heard_t = self.live_last_t, time.time()
        self.sheep.send('heard')
        self.set_phase('thinking')
        self.agent_say(text)

    def interrupt_local(self):
        """FAST TURN: you talk over him; his reply stops here (its rest is dropped)."""
        self.drop_id = max(self.drop_id, self.audio_id)
        self.interrupt_t = time.time()
        self.cake_asked = False                        # cut off: no cake
        self.reply_open = False
        self.speaker.stop()
        self.record('', '*(interrupted him)*')
        self.listen()

    def agent_say(self, text):
        """Words for the agent to answer now, as if the child said them (typed, or the cake note)."""
        self.agent_send({"type": "user_message", "text": text})

    # -------- the conversation
    def start(self, first=None):
        if self.args.brain == 'off':
            self.note = 'no brain (--brain off): buttons only'
            return
        self.session += 1
        self.tape.start(self.conversation_path('.wav'))
        self.film.start(self.conversation_path('.mp4'))
        self.you = self.him = self.tools = ''
        self.sheep.send('feel=calm')
        if self.args.brain == 'elevenlabs':
            self.set_phase('connecting')
            self.pending = first                   # said once the agent is connected
            threading.Thread(target=self._elevenlabs, args=(self.session,), daemon=True).start()
            return
        self.brain.start(self.sheep.context())
        if first:
            self.heard(first, show=first != CAKE_NOTE)
        else:
            self.speak(FIRST_MESSAGE, self.new_turn())

    def conversation_path(self, ext):
        """conversations/<date>_<time>_window.<ext> of the conversation going on (git-ignored)."""
        if not getattr(self, 'conv_name', None):
            d = os.path.join(ROOT, 'conversations'); os.makedirs(d, exist_ok=True)
            self.conv_name = os.path.join(d, time.strftime('%Y-%m-%d_%H%M%S') + '_window')
        return self.conv_name + ext

    def record(self, who, text):
        """Every conversation is saved as text (.md) and sound (.wav, the Tape)."""
        if not getattr(self, 'record_path', None):
            self.record_path = self.conversation_path('.md')
            with open(self.record_path, 'w', encoding='utf-8') as f:
                f.write(f"# Conversation {time.strftime('%Y-%m-%d %H:%M')} (laptop window, {self.args.brain})\n\n"
                        "| Time | Who | Said |\n|---|---|---|\n")
        with open(self.record_path, 'a', encoding='utf-8') as f:
            f.write(f"| {time.strftime('%H:%M:%S')} | {who} | {text.replace('|', '/')} |\n")

    def end(self, note='SPACE: talk to him'):
        wav = getattr(self, 'conv_name', None) and self.conversation_path('.wav')
        self.tape.stop()                           # the sound file of this conversation
        self.film.stop(wav)                        # ...and its video, with that sound
        self.record_path = self.conv_name = None   # the next conversation gets its own files
        self.session += 1
        self.new_turn()
        self.speaker.stop()
        if self.ws:
            try: self.ws.close()
            except Exception: pass
            self.ws = None
        self.note = note
        self.set_phase('idle')

    def new_turn(self):
        self.turn += 1
        self.reply_open = False
        self.say_only = False
        return self.turn

    def say(self, words):
        """Speak a line without the brain (to watch the mouth); then back to idle."""
        self.speaker.stop()
        self.speak(words, self.new_turn())
        self.say_only = True

    def listen(self):
        self.new_turn()
        self.you_live = ''
        if self.live_ears:
            self.live_ears.reset()
        self.set_phase('listening')
        if self.ears:
            self.ears.reset()
        self.you = ''
        self.ear.new_utterance()
        self.last_heard = time.time()

    def hear_words(self, text):
        """The child's words so far: he reacts to what they are about."""
        if self.phase == 'listening' and (c := self.ear.cue(text, time.time())):
            log('[listen] cue', c)
            self.sheep.send('cue=' + c)

    def heard(self, text, show=True):
        if show:
            self.you = text
        self.sheep.send('heard')                     # "got it"
        self.set_phase('thinking')
        threading.Thread(target=self._think, args=(text, self.new_turn()), daemon=True).start()

    def _think(self, text, turn):
        try:
            t0 = time.time()
            words = self.brain.reply(text, self.tool)
            log(f'[brain] {time.time() - t0:.1f}s: {words}')
        except Exception as e:
            log('[brain] error:', e)
            words = '啊？你再说一遍嘛。'
            self.note = f'brain error: {str(e)[:80]}'
        if turn == self.turn:
            self.speak(words or '嗯……', turn)

    def speak(self, words, turn):
        """Voice one sentence while the one before plays: he starts talking sooner."""
        self.him = words
        self.reply_open = True                      # more sentences may still come: don't start listening

        def run():
            for part in re.findall(r'[^。！？!?…]+[。！？!?…]*', words) or [words]:
                try:
                    pcm = tts(part, self.args.voice, self.args.rate, self.args.pitch)
                except Exception as e:
                    log('[voice] error:', e)
                    self.note = f'voice error: {str(e)[:80]}'
                    continue
                if turn != self.turn:
                    return
                self.speaker.play(pcm)
                if self.phase != 'speaking':
                    self.set_phase('speaking')
            if turn == self.turn:
                if self.phase != 'speaking':
                    self.set_phase('speaking')      # nothing voiced: tick() goes back to listening
                self.reply_open = False
        threading.Thread(target=run, daemon=True).start()

    # -------- every frame (main thread)
    def tick(self):
        if self.tag_plan and self.phase == 'speaking':
            while self.tag_plan and time.time() >= self.talk_t0 + self.tag_plan[0][0]:
                st = self.tag_plan.pop(0)[1]
                log('[tag]', st)
                if st != CAKE_TAG:
                    self.sheep.send('feel=' + st)
        if self.phase == 'speaking' and not self.speaker.playing() and not self.reply_open:
            self.mute_until = time.time() + 0.15          # his last word still echoes in the room
            if self.cake_asked:                           # [cake]: his thank-you is over, now it falls
                self.cake_asked = False
                log('[cake] tag: the cake falls')
                self.sheep.send('cake')
                self.agent_send({"type": "contextual_update", "text": CAKE_GIVEN_NOTE})
            if self.say_only:
                self.new_turn()
                self.set_phase('idle')
            else:
                self.listen()
        if self.phase == 'listening' and time.time() - self.last_heard > SILENT_END_S:
            log('[chat] nobody talks: bye')
            self.end('he stopped listening (20 s of silence). SPACE: talk again')

    # -------- the microphone (its own thread)
    def mic(self, pcm):
        self.tape.add(pcm, time.time() - len(pcm) / RATE)
        quiet = self.phase == 'speaking' or time.time() < self.mute_until
        if self.phase == 'listening' and not quiet and (lv := self.ear.level(pcm, time.time())) is not None:
            self.sheep.send(f'ear={lv:.2f}')            # he follows the child's voice
            if lv > 0:
                self.voice_end = time.time()            # timing: the child's last loud moment
        fast = self.args.brain == 'elevenlabs' and self.fast_turn and self.live_ears is not None
        if self.args.brain == 'elevenlabs' and self.live_ears and self.ws and (
                self.phase == 'listening' or (fast and self.phase in ('thinking', 'speaking'))) and (fast or not quiet):
            text, done = self.live_ears.feed(pcm)
            if text and text != self.you_live:
                self.you_live, self.live_last_t = text, time.time()
                self.last_heard = time.time()
                if fast and self.phase == 'speaking' and len(text) >= 2:   # you talk over him: he stops
                    log('[turn] you talked over him: he stops')
                    self.interrupt_local()
                elif fast and self.phase == 'listening':
                    self.hear_words(text)
            if done and text:
                log(f'[live] you said (local ears): {text}')
                self.live_ears.reset()
                if fast:
                    self.turn_done(text)
                self.you_live = ''
        if self.args.brain == 'elevenlabs':
            # always the real microphone, also while he talks: the child can interrupt him (use headphones,
            # or he hears himself and stops); ElevenLabs then sends an interruption
            ws = self.ws
            if ws and self.phase != 'connecting':
                data = np.zeros_like(pcm) if fast else pcm   # FAST TURN: your words go as text (turn_done)
                try: ws.send(json.dumps({"user_audio_chunk": base64.b64encode(data.tobytes()).decode()}))
                except Exception: pass
            return
        if self.phase != 'listening' or quiet:
            return
        text, done = self.ears.feed(pcm)
        if text and text != self.you:
            self.you = text
            self.hear_words(text)
            self.last_heard = time.time()
        if done and text:
            log('[you]', text)
            self.heard(text)


    # -------- ElevenLabs (the real agent: it hears, thinks and speaks itself)
    def _elevenlabs(self, s):
        from websockets.sync.client import connect
        agent, key = secret('ELEVENLABS_AGENT_ID'), secret('ELEVENLABS_API_KEY')
        try:
            if key:
                req = urllib.request.Request(
                    f"https://api.elevenlabs.io/v1/convai/conversation/get-signed-url?agent_id={agent}",
                    headers={"xi-api-key": key})
                url = json.load(urllib.request.urlopen(req, timeout=15))["signed_url"]
            else:
                url = f"wss://api.elevenlabs.io/v1/convai/conversation?agent_id={agent}"
            ws = connect(url, max_size=None)
        except Exception as e:
            log('[elevenlabs]', e)
            self.end(f'cannot reach ElevenLabs: {e}')
            return
        with ws:
            self.ws = ws
            ws.send(json.dumps({"type": "conversation_initiation_client_data"}))
            try:
                while s == self.session:
                    try:
                        msg = json.loads(ws.recv(timeout=0.2))
                    except TimeoutError:
                        msg = None
                    if msg:
                        self.on_message(msg, ws.send)
                    if self.reply_open and time.time() - self.last_audio > 0.7:   # every loop, not only on quiet
                        self.reply_open = False
            except Exception as e:
                if s == self.session:
                    log('[elevenlabs] closed:', e)
                    self.reply_open = False
                    self.end('ElevenLabs closed the conversation. SPACE: talk again')
            finally:
                if self.ws is ws:
                    self.ws = None

    def on_message(self, msg, send):
        """One message from the ElevenLabs agent. send(text) answers on the socket."""
        t = msg.get("type")
        if t == "conversation_initiation_metadata":
            m = msg["conversation_initiation_metadata_event"]
            log('[elevenlabs] open, audio', m.get("agent_output_audio_format"))
            send(json.dumps({"type": "contextual_update", "text": self.sheep.context()}))
            self.listen()
            if getattr(self, 'pending', None):
                send(json.dumps({"type": "user_message", "text": self.pending}))
                self.pending = None
        elif t == "user_transcript":
            self.words_t = 0.0
            if self.live_last_t:                           # how long ElevenLabs took after your last word
                log(f'[timing] ElevenLabs gave your words {time.time() - self.live_last_t:.1f}s after your last word')
            self.live_last_t = 0.0
            self.you = msg["user_transcription_event"]["user_transcript"]; self.last_heard = time.time()
            self.hear_words(self.you)
            self.heard_t = time.time()
            log('[you]', self.you)
            self.record('You', self.you)
            if self.phase == 'listening':
                self.sheep.send('heard')                       # "got it", then he thinks
                self.set_phase('thinking')
        elif t == "tentative_user_transcript":
            self.you = msg["tentative_user_transcription_event"]["user_transcript"]; self.last_heard = time.time()
            self.hear_words(self.you)                          # he reacts while the child talks
        elif t == "agent_response":
            raw = msg["agent_response_event"]["agent_response"]
            self.words_t = time.time()
            # the text of a reply that was just cut off arrives after the interruption: its tags must not move
            # him (it fired a stale [crying], 2026-12-14)
            if not (self.phase == 'listening' and time.time() - getattr(self, 'interrupt_t', 0) < 2.0):
                _, self.tag_plan = read_tags(raw)              # timed from his first sound (talk_t0)
                if any(st == CAKE_TAG for _, st in self.tag_plan):
                    self.cake_asked = True
            self.him = raw                                     # the window shows the tags (testing); the app hides them
            log('[him]', raw)
            self.record('Him', raw)
        elif t == "audio":
            ev = msg["audio_event"]
            rid = ev.get("event_id", 0)
            if rid <= self.drop_id:                            # a reply that was interrupted: not played
                return
            b = ev.get("audio_base_64")
            if not b:
                return
            self.audio_id = rid
            self.speaker.play(np.frombuffer(base64.b64decode(b), np.int16))
            self.last_audio = time.time()
            self.reply_open = True
            if self.phase != 'speaking':
                if self.voice_end:                             # how long the child waited, step by step
                    now, ve = time.time(), self.voice_end
                    def d(x): return f'{x - ve:.1f}s' if x > ve else '-'   # '-': came with or after his voice
                    log(f'[timing] you stopped -> heard {d(self.heard_t)} -> his words {d(self.words_t)} -> '
                        f'his voice arrives {now - ve:.1f}s -> you hear it ~{now - ve + Speaker.LATENCY:.1f}s')
                    self.voice_end = 0.0
                self.set_phase('speaking')
        elif t == "interruption":                              # the child talked over him
            self.interrupt_t = time.time()
            self.cake_asked = False                        # cut off: no cake
            # drop only the reply that was playing: the interruption's own event_id can be higher than
            # the next reply's audio ids (that dropped whole answers, 2026-12-14)
            self.drop_id = max(self.drop_id, self.audio_id)
            self.speaker.stop()
            self.reply_open = False
            if self.phase in ('speaking', 'thinking'):
                log('[elevenlabs] interrupted')
                self.record('', '*(interrupted him)*')
                self.listen()
        elif t == "ping":
            send(json.dumps({"type": "pong", "event_id": msg["ping_event"]["event_id"]}))
        elif t == "client_tool_call":
            c = msg["client_tool_call"]
            r = self.tool(c["tool_name"], c.get("parameters") or {})
            send(json.dumps({"type": "client_tool_result", "tool_call_id": c["tool_call_id"],
                             "result": r, "is_error": r.startswith("error")}))


# ------------------------------------------------------------------ the window

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--brain', choices=['elevenlabs', 'local', 'off'], default='elevenlabs',
                    help='off: no brain at all, never connects anywhere (tests: buttons, transitions, cake)')
    ap.add_argument('--model', help='local: qwen2.5:3b (default)')
    ap.add_argument('--voice', default='zh-CN-YunxiaNeural', help='Edge voice (edge-tts --list-voices)')
    ap.add_argument('--rate', default='+0%', help='voice speed, e.g. -10%%')
    ap.add_argument('--pitch', default='+0Hz', help='voice pitch, e.g. +20Hz')
    ap.add_argument('--asr', help='sherpa-onnx speech model dir (default: android/models/asr/sherpa-onnx-*)')
    ap.add_argument('--scale', type=int, default=3)
    args = ap.parse_args()

    os.environ.setdefault('PYGAME_HIDE_SUPPORT_PROMPT', '1')
    import pygame
    sheep = Sheep()
    speaker = Speaker()
    chat = Chat(sheep, speaker, args)
    mic = Mic(chat.mic)

    pygame.init()
    S = W * args.scale
    PANEL = 190
    SIDE = 450                               # the button panel on the right
    if args.brain == 'off':
        models = ["brain: off (tests: never connects to ElevenLabs)", "voice: none"]
    elif args.brain == 'elevenlabs':
        models = ["brain: ElevenLabs agent (paid)   ears: ElevenLabs",
                  "voice model: ElevenLabs agent voice (paid)"]
    else:
        models = [f"brain: {chat.brain.model} (Ollama, local)"
                  "   ears: sherpa-onnx (local)",
                  f"voice model: Microsoft Edge {args.voice} (free)"
                  + ('' if args.rate == '+0%' and args.pitch == '+0Hz' else f"  rate {args.rate} pitch {args.pitch}")]
    screen = pygame.display.set_mode((S + SIDE, S + PANEL))
    pygame.display.set_caption(f'懒羊羊 - {args.brain}')
    font_path = next((f for f in ['/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc',
                                  '/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf'] if os.path.exists(f)), None)
    font = pygame.font.Font(font_path, 18)
    small = pygame.font.Font(font_path, 14)
    clock = pygame.time.Clock()
    t0 = time.time()
    last = t0
    typing = None
    pygame.key.stop_text_input()
    for ln in models: log(ln)
    log(f'brain: {args.brain}. SPACE talk, ENTER type, C cake, ESC quit')

    @functools.lru_cache(maxsize=64)
    def text(t, f, color, keep):
        """Rendered lines of t wrapped to the window (cached: the text changes a few times a turn).
        keep > 0: the first keep lines, < 0: the last ones."""
        lines, cur = [], ''
        for ch in t:
            if f.size(cur + ch)[0] > S - 16:
                lines.append(cur); cur = ''
            cur += ch
        lines = (lines + [cur] if cur else lines)
        lines = lines[:keep] if keep > 0 else lines[keep:]
        return [f.render(ln, True, color) for ln in lines]

    frame = pygame.image.frombuffer(sheep.rgb, (W, H), 'RGB')   # shares sheep.rgb: always the latest frame
    big = pygame.Surface((S, S), 0, frame)

    # ---- the view: drag turns him, the wheel zooms, buttons for front / side / back / below
    view = {'yaw': 0.0, 'pitch': 0.10, 'zoom': 1.0}
    def set_view(yaw=None, pitch=None, zoom=None):
        if yaw is not None: view['yaw'] = yaw
        if pitch is not None: view['pitch'] = max(-1.4, min(1.4, pitch))
        if zoom is not None: view['zoom'] = max(0.5, min(8.0, zoom))
        sheep.send(f"look=0,-1,{view['zoom']:.3f},{view['pitch']:.3f}")

    # ---- the buttons (right panel): everything he can do, as the character core names it
    state = {'tpose': False}
    def tpose():
        state['tpose'] = not state['tpose']
        for ev in (['set=20:1.3', 'set=23:-1.3'] if state['tpose'] else ['set=20', 'set=23']):
            sheep.send(ev)
    # ---- TRANSITION: see how he goes from one state to another (optionally while talking, in slow motion)
    tr = {'from': 'scared', 'to': 'crying', 'gap': 3.0, 'talk': False, 'slow': False,
          'plan': [], 'clock': 0.0, 'on': False}
    def tr_play():
        a, b, g = tr['from'], tr['to'], tr['gap']
        tr['plan'] = [(0.0, 'feel=calm'), (0.0, 'state=talk' if tr['talk'] else 'state=idle'),
                      (1.0, 'feel=' + a), (1.0 + g, 'feel=' + b), (1.0 + g + 8.0, 'end')]
        tr['clock'], tr['on'] = 0.0, True
        log(f'[transition] {a} -> {b} after {g:g}s' + (' while talking' if tr['talk'] else '') + (' (slow x4)' if tr['slow'] else ''))
    def tr_tick(dt):
        """Runs the transition scene on the scene clock (slow motion slows it too)."""
        if not tr['on']:
            return
        tr['clock'] += dt
        while tr['plan'] and tr['clock'] >= tr['plan'][0][0]:
            ev = tr['plan'].pop(0)[1]
            if ev == 'end':
                tr['on'] = False
                if tr['talk']:
                    sheep.send('loud=0'); sheep.send('state=idle')
                return
            sheep.send(ev)
        if tr['talk']:                               # his voice: syllables (0.13 s on, 0.1 s off)
            sheep.send(f"loud={0.7 if int(tr['clock'] * 30) % 7 < 4 else 0.0}")
    def transition_buttons():
        names = sheep.names(4)
        def pick(key, n): tr[key] = n
        items = [('from:', lambda: None, None)]
        items += [(n, (lambda n=n: pick('from', n)), (lambda n=n: tr['from'] == n)) for n in names]
        items += [None, ('to:', lambda: None, None)]
        items += [(n, (lambda n=n: pick('to', n)), (lambda n=n: tr['to'] == n)) for n in names]
        items += [None, ('▶ play', tr_play, lambda: tr['on'])]
        items += [(f'gap {g:g}s', (lambda g=g: pick('gap', g)), (lambda g=g: tr['gap'] == g)) for g in (1.5, 3.0, 5.0)]
        items += [('while talking', lambda: pick('talk', not tr['talk']), lambda: tr['talk']),
                  ('slow x4', lambda: pick('slow', not tr['slow']), lambda: tr['slow'])]
        return items

    def alone_buttons():
        """One row per feeling: the feeling (he feels it, and alone he keeps picking its moves), then its moves."""
        items = []
        for feel, moves in ALONE:
            if items:
                items.append(None)                   # a new row
            if feel:
                items.append((feel + ':', (lambda f=feel: sheep.send(f'drive={f}:0.9')), None))
            items += [(m, (lambda m=m: sheep.send('act=' + m)), None) for m in moves]
        items += [None, ('calm all', lambda: [sheep.send(f'drive={n}:0') for n in ('hungry', 'bored', 'fear', 'joy')]
                         + [sheep.send('drive=sleepy:0.35')], None)]
        return items

    sections = [
        ('VIEW   drag: turn   wheel: zoom', [
            ('T-pose', tpose, lambda: state['tpose']),
            ('front', lambda: set_view(0, 0.10, 1), None), ('side', lambda: set_view(1.57, 0.10), None),
            ('back', lambda: set_view(3.14, 0.10), None), ('below', lambda: set_view(None, 1.2), None),
            ('above', lambda: set_view(None, -0.9), None), ('zoom hands', lambda: set_view(None, None, 3.5), None)]),
        ('STATE   (what the agent picks)', [(n, (lambda n=n: sheep.send('feel=' + n)), None) for n in sheep.names(4)]),
        ('TRANSITION   from -> to, then play', transition_buttons()),
        ('PHASE   (automatic: the conversation)', [(n, (lambda n=n: sheep.send('state=' + n)), None) for n in sheep.names(0)]),
        ('ALONE   feeling: makes him feel it   moves: play one now', alone_buttons()),
        ('LISTEN   (he reacts to what the child says)', [('cue ' + c, (lambda c=c: [sheep.send('state=listen'), sheep.send('cue=' + c)]), None) for c, _ in LISTEN_CUES]
         + [('cup-ear', lambda: sheep.send('act=cup-ear'), None), ('got it', lambda: sheep.send('heard'), None)]),
        ('BODY   (played by the states, talking, listening)', [(n, (lambda n=n: sheep.send('act=' + n)), None) for n in BODY_MOVES]),
        # actions and reactions are off (2026-12-13): states and feelings are enough
        # ('ACTION', [(n, (lambda n=n: sheep.send('act=' + n)), None) for n in sheep.names(2)]),
        # ('REACTION', [(n, (lambda n=n: sheep.send('react=' + n)), None) for n in sheep.names(3)]),
        ('TURN   (only when no conversation is on)', [
            ('FAST TURN', lambda: chat.set_fast_turn(on=not chat.fast_turn), lambda: chat.fast_turn)]
         + [(f'silence {g:g}s', (lambda g=g: chat.set_fast_turn(silence=g)), (lambda g=g: chat.turn_silence == g))
            for g in (0.4, 0.6, 0.8, 1.0)]),
        ('TEST', [('tap him', lambda: sheep.send('tap'), None),
                  ('say a line', lambda: chat.say('你好呀，我是懒羊羊！今天的青草蛋糕真好吃，嘻嘻！'), None),
                  ('cake falls', chat.cake, None),
                  ('reset', lambda: [sheep.send(e) for e in ('state=idle', 'feel=calm')], None)]),
    ]
    buttons = []                                     # (rect, label, action, is_on)
    y = 8
    for title, items in sections:
        heads = [(title, y)]
        y += 20
        x = S + 8
        for item in items:
            if item is None:                         # row break
                x, y = S + 8, y + 26
                continue
            label, fn, on = item
            w = small.size(label)[0] + 14
            if x + w > S + SIDE - 8:
                x, y = S + 8, y + 26
            buttons.append((pygame.Rect(x, y, w, 22), label, fn, on))
            x += w + 4
        y += 32
        buttons.append((None, title, None, heads[0][1]))     # a section title
    drag = None

    running = True
    while running:
        for e in pygame.event.get():
            if e.type == pygame.QUIT:
                running = False
            elif e.type == pygame.TEXTINPUT and typing is not None:
                typing += e.text
            elif e.type == pygame.MOUSEBUTTONDOWN and e.button == 1:
                if e.pos[0] < S and e.pos[1] < S:
                    drag = e.pos
                for rect, label, fn, on in buttons:
                    if rect and rect.collidepoint(e.pos):
                        log('[button]', label)
                        fn()
            elif e.type == pygame.MOUSEBUTTONUP and e.button == 1:
                drag = None
            elif e.type == pygame.MOUSEMOTION and drag:
                dx, dy = e.pos[0] - drag[0], e.pos[1] - drag[1]
                drag = e.pos
                set_view(view['yaw'] + dx * 0.01, view['pitch'] + dy * 0.01)
            elif e.type == pygame.MOUSEWHEEL:
                set_view(zoom=view['zoom'] * 1.15 ** e.y)
            elif e.type == pygame.KEYDOWN:
                if typing is not None:
                    if e.key == pygame.K_RETURN:
                        if typing.strip(): chat.typed(typing.strip())
                        typing = None; pygame.key.stop_text_input()
                    elif e.key == pygame.K_ESCAPE:
                        typing = None; pygame.key.stop_text_input()
                    elif e.key == pygame.K_BACKSPACE:
                        typing = typing[:-1]
                elif e.key == pygame.K_ESCAPE:
                    running = False
                elif e.key == pygame.K_SPACE:
                    chat.tap()
                elif e.key == pygame.K_RETURN:
                    typing = ''; pygame.key.start_text_input()
                elif e.key == pygame.K_c:
                    chat.cake()
        keys = pygame.key.get_pressed()
        if typing is None and (keys[pygame.K_RIGHT] or keys[pygame.K_LEFT]):
            view['yaw'] += (keys[pygame.K_RIGHT] - keys[pygame.K_LEFT]) * 0.04

        now = time.time()
        dt, last = min(0.1, now - last), now
        if tr['slow']:
            dt *= 0.25                                 # slow motion: the whole sheep, to see the in-between frames
        tr_tick(dt)
        chat.tick()
        if chat.phase == 'speaking':
            sheep.send(f'loud={speaker.loudness():.3f}')
        sheep.step(dt, now - t0, view['yaw'])
        chat.film.frame(sheep.rgb)                     # the conversation video (only while one goes on)

        pygame.transform.scale(frame, (S, S), big)
        screen.blit(big, (0, 0))
        pygame.draw.rect(screen, (24, 24, 32), (0, S, S, PANEL))
        pygame.draw.rect(screen, (32, 32, 44), (S, 0, SIDE, S + PANEL))
        mouse = pygame.mouse.get_pos()
        for rect, label, fn, on in buttons:
            if rect is None:
                screen.blit(text(label, small, (120, 200, 140), 1)[0], (S + 8, on)); continue
            lit = on() if on else False
            pygame.draw.rect(screen, (90, 140, 90) if lit else (70, 70, 95) if rect.collidepoint(mouse) else (50, 50, 66),
                             rect, border_radius=5)
            screen.blit(text(label, small, (235, 235, 245), 1)[0], (rect.x + 7, rect.y + 1))
        y = S + 6
        lines = [(small, ln, (120, 200, 140), 1) for ln in models]
        lines.append((small, f"{chat.phase.upper()}   {sheep.desc}   {chat.tools}", (150, 150, 170), 1))
        if tr['on']:
            lines.append((small, f"TRANSITION {tr['from']} -> {tr['to']}   scene {tr['clock']:.1f}s"
                          + ('   (slow x4)' if tr['slow'] else ''), (255, 210, 120), 1))
        if typing is not None:
            lines.append((font, '⌨ ' + typing + '▏', (255, 230, 120), -2))
        elif chat.phase == 'listening' and chat.you_live and chat.you_live != chat.you:
            lines.append((font, '你…: ' + chat.you_live, (150, 150, 165), -2))   # grey: as you speak (local ears)
        elif chat.you:
            lines.append((font, '你: ' + chat.you, (160, 210, 255), -2))
        if chat.him:
            lines.append((font, '羊: ' + chat.him, (255, 255, 255), 3))
        for f, t, color, keep in lines:
            for surf in text(t, f, color, keep):
                screen.blit(surf, (8, y)); y += surf.get_height() + 2
        hint = chat.note if chat.phase == 'idle' else 'SPACE: stop / interrupt   ENTER: type   C: cake'
        screen.blit(text(hint, small, (110, 110, 130), 1)[0], (8, S + PANEL - 20))
        pygame.display.flip()
        clock.tick(30)
        if os.environ.get('SHEEP_SNAPSHOT') and pygame.time.get_ticks() > 3000:   # tests: a picture of the window
            pygame.image.save(screen, os.environ['SHEEP_SNAPSHOT']); running = False

    chat.end()
    if chat.film.saving:
        chat.film.saving.join(30)                  # let the last video finish saving
    mic.close()
    pygame.quit()


if __name__ == '__main__':
    main()
