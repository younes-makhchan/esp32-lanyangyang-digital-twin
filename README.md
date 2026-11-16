# ESP32 懒羊羊 digital twin

A small talking 懒羊羊 (Lazy Sheep) that lives on an **ESP32-S3** with a **240×240 touch screen**
([Ryzobee RootMaker](https://www.ryzobee.com/) board). He is a real-time **3D character** drawn by a software
renderer on the board. He breathes, blinks, looks around, yawns, gets hungry and falls asleep by himself. You can
talk to him in Chinese or English: he listens through his own microphone, an **ElevenLabs agent** (reached
through your phone) hears, thinks and speaks for him, and he answers through his own speaker, with his face and
body acting out what he says.

```
            RootMaker (ESP32-S3)                                  Android phone (sheep-app)
  ┌─────────────────────────────────────┐   Wi-Fi hotspot   ┌──────────────────────────────────┐
  │ 3D renderer + character (body/face) │ ◄── JSON :8080 ──►│ Mind: drives, moods, own lines   │
  │ touch: tap = "listen", drag = turn  │   states, emotions│ AgentChat: one live conversation │
  │ Yoke Voice CI1302: mic + speaker    │ ◄── audio :8081 ─►│   Opus -> PCM up, voice PCM down │
  │   Opus mic up, PCM reply down       │   Opus / PCM      │   tools -> emotions, scenes      │
  └─────────────────────────────────────┘                   └───────────────┬──────────────────┘
                                                                            │ WebSocket
                                                              ElevenLabs Agent (persona, LLM, voice)
```

## What is in here

| Part | Where | What it does |
|---|---|---|
| Firmware | `src/`, `platformio.ini` | PlatformIO / Arduino, LVGL 9. Launcher (懒羊羊, brightness), the sheep screen, phone link and voice. |
| 3D renderer | `src/render3d.*`, `src/r3d_port.h` | Small software rasteriser: textured, skinned mesh, z-buffer, into an LVGL canvas. |
| Character | `src/character/` | Pure C, no platform code: states (idle, listen, think, talk, sleep), 8 emotions whose level plays the body (laugh, cry, shiver...), 6 gestures for the agent, drives (sleepy, hungry, bored, fear, joy) and procedural life. |
| Model glue | `src/sheep.*`, `src/sheep_model.*` | Poses the bones and picks the face from the character every frame; touch handling. |
| Phone link | `src/phone_link.*` | Joins the phone hotspot, JSON-lines TCP link to the app (protocol documented in `phone_link.h`). |
| Voice | `src/voice.*` | Yoke Voice module (CI1302) on UART1: mic → Opus → phone, phone → PCM → speaker, mouth follows loudness. |
| Phone app | `sheep-app/` | Kotlin Android app "SheepBuddy": bridges the sheep's mic and speaker to the ElevenLabs agent (`Agent.kt`, `AgentChat.kt`), turns its tool calls into the sheep's feelings and scenes, keeps his mind. Old path (no agent ID): sherpa-onnx ASR + Qwen + TTS. |
| Model converter | `scripts/glb_to_model.py` | Turns a rigged, textured `.glb` (e.g. from Meshy AI) into `src/model_data.c/.h` for the board. |
| PC preview | `tools/preview/` | Builds the same character + renderer on a PC and renders scenes to GIF, so you can try animations without flashing. |

## You need

- Ryzobee RootMaker (ESP32-S3, 16 MB flash, PSRAM) and the **Yoke Voice** module (for his own mic and speaker).
- An Android phone (8.0+) with a hotspot.
- An **ElevenLabs** account with an agent (see [ElevenLabs agent](#elevenlabs-agent)) and an API key.
- The rigged, textured character model (`models/*.glb`, Meshy AI) and its converted form (`src/model_data.*`)
  are in the repository, so the firmware builds without converting anything.

## Setup

### 1. Secrets

```bash
cp include/secrets.example.h include/secrets.h     # git-ignored
```

Fill in `WIFI_SSID` / `WIFI_PASSWORD` (your phone hotspot), `ELEVENLABS_AGENT_ID` and `ELEVENLABS_API_KEY`,
and optionally `PHONE_HOST`. Both the firmware and the Android app read keys from
this one file at build time; nothing is committed.

### 2. Convert the 3D model

```bash
python -m venv venv
venv/bin/pip install numpy pillow scipy pymeshlab          # Windows: venv\Scripts\pip ...
venv/bin/python scripts/glb_to_model.py models/character.glb
# options: --tris 6000 --tex 256
```

This writes `src/model_data.c`, `src/model_data.h` (committed, so this step is only needed after changing the
model or the face pictures). The exact command for the committed model:
`venv/bin/python scripts/glb_to_model.py models/Meshy_AI_Sheep_Child_20261109_character.glb --name sheep_mdl --face models/Meshy_AI_Sheep_Child_20261109_character.face.json`

### 3. Libraries in `lib/`

`lib/` is committed and holds vendored libraries, including `lib/ci1302` (the Yoke Voice protocol library from
[Ryzobee/ryzobee-idf-components](https://github.com/Ryzobee/ryzobee-idf-components), `components/yoke_voice`).
Copy it in before building.

### 4. Flash the board

Needs [PlatformIO](https://platformio.org/) and a USB-C data cable.

```bash
pio run -e rootmaker -t upload       # build and flash
pio device monitor -b 115200         # serial log
```

- **`Failed to connect to ESP32-S3`:** unplug, hold **BOOT**, plug in, release BOOT, upload again.
- If the build fails on `Rootmaker_btn.h` / `Rootmaker_lcd.h`, build once more:
  `scripts/ensure_ryzobee_symlinks.py` fixes case mismatches in the Ryzobee library (Linux).
- Linux serial permission: `sudo usermod -aG dialout $USER`, then log out and in.

### 5. Android app

```bash
cd sheep-app
./gradlew assembleDebug              # Windows: gradlew.bat assembleDebug
adb install -r app/build/outputs/apk/debug/app-debug.apk
```

- The Android SDK path goes in `sheep-app/local.properties` (`sdk.dir=...`, git-ignored).
- The app links `android/app/libs/sherpa-onnx-2.0.1.aar` (kept in the repo, ~48 MB).
- **Only for the old path** (no agent): the speech-recognition model (not in git, ~200 MB). Download the sherpa-onnx streaming zipformer zh-en model
  (`sherpa-onnx-...-streaming-zipformer-transducer-zh-en-...`) and push it into the app's files:
  ```bash
  adb push <model-dir> /data/local/tmp/asr
  adb shell run-as com.charactertwin.sheep mkdir -p files/models
  adb shell run-as com.charactertwin.sheep cp -r /data/local/tmp/asr files/models/asr
  ```
  The folder must contain `encoder.int8.onnx`, `decoder.onnx`, `joiner.int8.onnx` and `tokens.txt`.

### 6. ElevenLabs agent

Create it at <https://elevenlabs.io/app/agents> → *Create agent* → blank.

- **Voice / language:** a young, playful voice; language Chinese (add English as an extra language if you like).
- **Audio formats** (Advanced): agent output **PCM 16000 Hz** and user input **PCM 16000 Hz**. The app refuses
  any other format.
- **System prompt and first message:** copy them from [`sheep-app/agent_prompt.md`](sheep-app/agent_prompt.md).
  At the start of each conversation the app sends how the sheep feels right now (sleepy, hungry, just woken
  up...) as a contextual update.
- **First message:** e.g. `嘻嘻，你来啦！`
- **Client tools** (Tools → Add tool → Client; *Wait for response* off). Names and values must match exactly:

  | Tool | Parameters | Description to give it |
  |---|---|---|
  | `set_emotion` | `emotion` (string, enum: `calm happy sad scared shy smug angry sleepy`), `intensity` (integer 1–3) | Show how you feel, once at the start of every reply. The level plays the body (happy 3 laughs, sad 3 cries, scared shivers, angry 3 stomps, sleepy yawns). |
  | `do_action` | `action` (string, enum: `wave nod head-shake eat scratch-head hide`) | A gesture a feeling can't show, at most one per reply. `eat` only when you really get food. |
  | `go_to_sleep` | none | When the child says good night or tells you to sleep. You fall asleep after this reply. |

- Optional: enable the **End conversation** system tool, so the agent can say goodbye and hang up by itself.
- Copy the agent ID (`agent_...`) into `ELEVENLABS_AGENT_ID`. With `ELEVENLABS_API_KEY` set, the app connects
  through a signed URL, so the agent can stay private (the key needs Conversational AI access).

## Use

1. Turn on the phone hotspot, open the app, then power the board; it joins the hotspot and connects to the app.
2. On the board, tap the **懒羊羊** icon.
3. **Tap** him (or the big button, or say his wake word) to start a conversation. Talk; he nods while you
   speak, thinks, answers, and listens again. Tap while he talks to interrupt him; tap while he listens, or stay
   quiet for 20 s, to end the conversation.
4. **Drag sideways** to turn him around; he swings back to face you.
5. Leave him alone and he gets bored, hungry and falls asleep. Waking him up makes him grumpy.

## Try animations on a PC

```bash
cd tools/preview
make                                  # needs src/model_data.c (step 2)
make gif SCENE="4 20 2:act=yawn"      # 4 s at 20 fps, yawn at 2 s -> out/scene.gif
```

## History

The project started as an AMap turn-by-turn bike navigation display on the same board. That code is in the git
history (up to commit `c2321f5`).

## Notes

- 懒羊羊 is a character from *Pleasant Goat and Big Big Wolf* (喜羊羊与灰太狼). This is a personal, non-commercial
  fan project; no character model or artwork is distributed here.
- Qwen, ElevenLabs and sherpa-onnx have their own terms and licences; use your own keys.

## License

[MIT](LICENSE) for the code in this repository.
