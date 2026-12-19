"""Offline test of the window's ElevenLabs message handling (no network, no ElevenLabs):
    venv/bin/python tools/sim/test_stream.py"""
import base64, json, os, sys, time, types
sys.argv = ['x']; sys.path.insert(0, os.path.dirname(__file__))
import numpy as np
import sheep_sim as m


class FakeSheep:
    def __init__(self): self.sent = []
    def send(self, ev): self.sent.append(ev)
    def context(self): return 'ctx'


class FakeSpeaker:
    LATENCY = 0.08
    def __init__(self): self.played, self.stops = 0, 0
    def play(self, pcm): self.played += len(pcm)
    def stop(self): self.stops += 1
    def playing(self): return False


def chat():
    c = m.Chat(FakeSheep(), FakeSpeaker(), types.SimpleNamespace(brain='elevenlabs', live=False))
    c.session = 1
    c.record = lambda *a: None               # tests save no conversation files
    c.tape.start = lambda *a: None
    c.film.start = lambda *a: None
    return c


def audio(rid, n=1600):
    return {"type": "audio", "audio_event": {"event_id": rid,
            "audio_base_64": base64.b64encode(np.zeros(n, np.int16).tobytes()).decode()}}


out = []
send = out.append
ok = True
def check(name, cond):
    global ok
    ok &= bool(cond)
    print(('ok   ' if cond else 'FAIL ') + name)

# 1. interruption: audio of the interrupted reply that is still in flight is not played
c = chat(); c.on_message({"type": "conversation_initiation_metadata", "conversation_initiation_metadata_event": {}}, send)
c.on_message(audio(5), send)
check('reply 5 plays and he speaks', c.speaker.played == 1600 and c.phase == 'speaking')
c.on_message({"type": "interruption", "interruption_event": {"event_id": 5}}, send)
check('interruption: back to listening', c.phase == 'listening')
c.on_message(audio(5), send)
check('stale audio of reply 5 dropped', c.speaker.played == 1600)
c.on_message(audio(7), send)
check('next reply 7 plays', c.speaker.played == 3200)
# the bug seen 2026-12-14: an interruption id higher than the next reply's audio must not drop it
c.on_message({"type": "interruption", "interruption_event": {"event_id": 40}}, send)
c.on_message(audio(8), send)
check('high interruption id: next reply 8 still plays', c.speaker.played == 4800)

# 2. a tap stops the reply: its rest is dropped too
c.tap()
c.on_message(audio(8), send)
check('tap: rest of reply 8 dropped', c.speaker.played == 4800 and c.phase == 'listening')

# 3. final transcript -> "got it" + thinking; tentative words -> listening cue
c = chat(); c.listen()
c.on_message({"type": "tentative_user_transcript", "tentative_user_transcription_event": {"user_transcript": "我想吃蛋糕"}}, send)
check('tentative words give a cue while talking', 'cue=food' in c.sheep.sent)
c.on_message({"type": "user_transcript", "user_transcription_event": {"user_transcript": "我想吃蛋糕"}}, send)
check('final words: heard + thinking', 'heard' in c.sheep.sent and c.phase == 'thinking')

# 4. the reply-end check runs every loop (here: the loop body's rule)
c.on_message(audio(9), send); c.last_audio = time.time() - 1
if c.reply_open and time.time() - c.last_audio > 0.7: c.reply_open = False
check('reply ends after 0.7 s without audio', not c.reply_open)

# 5. pings are answered
out.clear(); c.on_message({"type": "ping", "ping_event": {"event_id": 3}}, send)
check('ping -> pong', json.loads(out[0]) == {"type": "pong", "event_id": 3})
# 6. cake / typing go to the agent as user messages (no local brain with ElevenLabs)
sent = []
c = chat(); c.ws = types.SimpleNamespace(send=sent.append); c.listen()
c.cake()
check('cake while listening -> user_message', json.loads(sent[-1]) == {"type": "user_message", "text": m.CAKE_NOTE})
c.typed('你好')
check('typed -> user_message', json.loads(sent[-1]) == {"type": "user_message", "text": "你好"})
# 7. the cut-off reply's text comes after the interruption: its tags do not move him
c = chat(); c.listen(); c.on_message(audio(20), send)
c.on_message({"type": "interruption", "interruption_event": {"event_id": 20}}, send)
c.on_message({"type": "agent_response", "agent_response_event": {"agent_response": "[crying] 呜..."}}, send)
check('cut-off reply: its tags are ignored', c.tag_plan == [])
# 8. [cake]: the child gave him one in words; it falls when his thank-you is over, the agent is only told
sent = []
c = chat(); c.ws = types.SimpleNamespace(send=sent.append); c.listen()
c.on_message({"type": "agent_response", "agent_response_event": {"agent_response": "[excited] 真的吗？谢谢你！[cake]"}}, send)
c.on_message(audio(30), send)
c.tick()
check('[cake] not a state, no cake while he talks', 'cake' not in c.sheep.sent and 'feel=cake' not in c.sheep.sent)
c.reply_open = False; c.tick()
check('[cake]: falls after his words', c.sheep.sent.count('cake') == 1 and c.phase == 'listening')
check('[cake]: the agent is told, not asked', json.loads(sent[-1]) == {"type": "contextual_update", "text": m.CAKE_GIVEN_NOTE})
c = chat(); c.listen()
c.on_message({"type": "agent_response", "agent_response_event": {"agent_response": "[excited] 真的吗？[cake]"}}, send)
c.on_message(audio(31), send)
c.on_message({"type": "interruption", "interruption_event": {"event_id": 31}}, send)
c.tick()
check('[cake]: cut off before the end -> no cake', 'cake' not in c.sheep.sent)
print('ALL OK' if ok else 'SOME FAILED'); sys.exit(0 if ok else 1)
