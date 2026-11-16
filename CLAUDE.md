# CLAUDE.md

Guidance for Claude Code in this repository. **Read "Before you start (Windows)" first** if this is a new
machine. Last updated 2026-11-16 (moved from a Linux PC to Windows).

## What this is

**懒羊羊 (Lan Yangyang) digital twin**: the lazy little sheep from *喜羊羊与灰太狼*, alive on a small screen,
that a child (3-10) can talk to. Personal, non-commercial fan project.

- **Board:** Ryzobee **RootMaker** (ESP32-S3, 16 MB flash, PSRAM, 240x240 touch LCD) + **Yoke Voice** module
  (CI1302 chip: microphone + speaker, Opus over UART). Firmware: PlatformIO, Arduino framework, env `rootmaker`.
  It renders a 3D sheep (own software renderer) and acts: states, emotions, actions, drives (sleepy, hungry,
  bored, fear, joy), face pictures.
- **Phone app** (`sheep-app/`, Android, Kotlin, package `com.charactertwin.sheep`, label "Lan Yangyang"):
  connects to an **ElevenLabs Conversational AI agent** (persona, LLM, voice) over WebSocket and bridges the
  board's mic/speaker to it. The agent moves the sheep with client tools (`set_emotion`, `do_action`,
  `go_to_sleep`). The app also has a **🎬 Studio** screen to play every state / emotion / action on the
  sheep and keep notes per item.
- **Link:** the board joins the phone's **hotspot** after 开始 is pressed on its home screen; the app listens
  on TCP 8080 (JSON lines: state, emotion, actions, mic, hush...) and 8081 (audio frames B/P/M/F up,
  T/M/D down). See `src/phone_link.cpp`, `src/voice.cpp`, `SheepLink.kt`, `SheepAudio.kt`.

## Before you start (Windows) - prepare these

Ask the user for anything missing; never invent keys.

1. **Secrets** (not in git): copy `include/secrets.example.h` to `include/secrets.h` and fill in
   `WIFI_SSID` / `WIFI_PASSWORD` (the phone hotspot), `ELEVENLABS_AGENT_ID` (`agent_...`) and
   `ELEVENLABS_API_KEY` (`sk_...`). The user has them on the old PC / in their ElevenLabs account. Both the
   firmware and the Android build read this one file.
2. **PlatformIO:** VS Code + PlatformIO extension, or `pip install platformio` (then `pio` is on PATH;
   on the old Linux PC it was `~/.platformio/penv/bin/pio`). The first build downloads the ESP32 toolchain.
   `scripts/ensure_ryzobee_symlinks.py` (pre-script) only fixes header case on Linux; on Windows it should do
   nothing. If it fails creating symlinks, it is safe to skip.
3. **USB:** the board shows up as a COM port (USB CDC; the old PC used /dev/ttyACM0). If upload cannot find
   it: `pio device list`, then `pio run -e rootmaker -t upload --upload-port COMx`. Install the ESP32-S3 USB
   driver only if Windows does not see it.
4. **Android:** JDK 17 and the Android SDK (Android Studio is easiest). Create `sheep-app/local.properties`
   (git-ignored) with `sdk.dir=C\:\\Users\\<you>\\AppData\\Local\\Android\\Sdk`. `adb` is in
   `<sdk>\platform-tools`. The phone is a Samsung (USB debugging on).
5. **ElevenLabs agent** (dashboard, not code): system prompt + tool definitions are in
   `sheep-app/agent_prompt.md` (keep the dashboard in sync with it); audio **PCM 16000 Hz** in and out;
   language Chinese (+English). README "ElevenLabs agent" has the details.
6. **Python (only to change the model or face pictures):** `python -m venv venv`,
   `venv\Scripts\pip install numpy pillow scipy pymeshlab`. The converted model (`src/model_data.*`) is
   committed, so normal builds do not need this.
7. **PC preview (optional, for checking animations/faces before flashing):** `tools/preview` needs `make` +
   `g++` (MSYS2 or WSL on Windows). Very useful: every visual change was checked there first.

## Commands

```bash
pio run -e rootmaker                       # build firmware
pio run -e rootmaker -t upload             # flash (add --upload-port COMx if needed)
pio device monitor -b 115200               # serial log

cd sheep-app
gradlew.bat assembleDebug testDebugUnitTest          # Windows (Linux: ANDROID_HOME=... ./gradlew ...)
adb install -r app\build\outputs\apk\debug\app-debug.apk
adb shell monkey -p com.charactertwin.sheep -c android.intent.category.LAUNCHER 1
adb logcat -s Agent AgentChat SheepStudio  # app logs (SheepStudio = the studio's notes)

# model + face pictures (only after changing scripts/glb_to_model.py or the model):
venv\Scripts\python scripts/glb_to_model.py models/Meshy_AI_Sheep_Child_20261109_character.glb --name sheep_mdl --face models/Meshy_AI_Sheep_Child_20261109_character.face.json

# PC preview: frames of a scene (seconds fps events...), see tools/preview/preview.cpp for events
cd tools/preview && make && ./preview out 4 4 0.2:act=wave 2:emo=happy:0.95 3:face=4.1.6
#   PREVIEW_BG=07E0 renders on green (shows holes in the mesh)
```

## Code map

- `src/main.cpp` board init, loop; `phone_link_start()` / `voice_start()` run once after 开始 on the home page.
- `src/launcher.cpp` home page: sheep face, "懒羊羊", big 开始 button, brightness sun, battery.
- `src/sheep.cpp` the sheep screen (canvas, overlays, name tables for actions/reactions, demo scenes).
- `src/character/` pure C character core: `character.c` (states, emotions + intensity -> body clips,
  reactions, drives, idle life, blinking, lip movement), `clips.c` (keyframed action clips), `pose.h`.
- `src/sheep_model.cpp` pose -> bones + **face pictures** (eye / brow / mouth texture patches, chosen per
  frame; `sheep_model_force_face()` for tests), extra parts (snot bubble, tears, sweat, drool, **palms**).
- `src/render3d.cpp` software 3D renderer; `src/model_data.*` generated model (committed).
- `scripts/glb_to_model.py` GLB -> C model: decimation, rig repair (arms freed from wool, ears, jaw),
  **paints the face picture variants** (EYE_/BROW_/MOUTH_VARIANTS) and measures the palms.
- `src/voice.cpp` Yoke Voice: mic Opus up, PCM down to the speaker, loudness -> mouth, marks.
- `sheep-app/.../`: `MainActivity` (chat UI), `AgentChat` (conversation controller + tool handling + the
  emotion/gesture lists), `Agent` (ElevenLabs WebSocket), `StudioPanel`, `SheepLink` / `SheepAudio`,
  `SheepMic` / `SheepVoice`, `PhoneMic` / `PhoneSpeaker`, `Mind` (drives copy + keyword reactions).
- `reactions/` the user's screenshots from the cartoon, one folder per expression (angry, happy, talking,
  idle-listening, scream, sad, sad-pain, upset, shocked, bored, confused, teeth), files named by what they
  show (e.g. `talking/08-grin-thumbs-up.png`): the reference for faces.
- Legacy, not built: `src_backup_idf/`, demo folders. (The old `android/` app was removed from git.)

## Design decisions so far (keep them)

- **Agent tools = feelings, not animations.** 8 emotions (`calm happy sad scared shy smug angry sleepy`,
  intensity 1-3) whose level plays the body (happy 3 laughs, sad 1 sighs / 3 cries, scared shivers, shy
  blushes, angry 3 stomps, sleepy yawns) + 6 gestures (`wave nod head-shake eat scratch-head hide`) +
  `go_to_sleep`. `excited` is accepted as happy. Everything else is automatic body life. Removed for good:
  disgust, chin-tap, flinch, point, doze.
- **Eyes like the cartoon:** small black **dots** by default; big white eyes only for strong moments
  (startle, scared, food, very excited); `^ ^` for shy / lick / laugh; heavy lid over half a dot for sleepy.
- Tools, not ElevenLabs audio tags (tested: the agent used tools reliably; tags not needed now).
- The agent never corrects a child who mishears his name (羊羊 -> 娘娘); he just answers.
- App UI text in English; agent prompt in Chinese. Child-safety guardrails in the prompt stay.

## Where we are / next steps

Done last: face pictures painted (7 eyes, 5 brows, 12 mouths incl. teeth, scream, wavy, pout) and the palm
fix. **The new brows and mouths are on the board but not used yet.** Next, agreed with the user:

1. **Expression system:** each `reactions/` folder becomes a named expression = eyes + brows + mouth set +
   hands + head; the mood picks among them. Start with **talking** (the mouth constantly opens and closes,
   cycling through that mood's mouths, with its brows/eyes held and hand gestures like fist pump, thumbs up,
   hands together, hand to chin) and **listening** (small mouth shapes, small nods, hand to chin).
2. A "Face" section in the studio to flip through every picture.
3. Syllable timing from ElevenLabs alignment (`audio_event.alignment`: chars + start times per chunk;
   1 Chinese character = 1 syllable) sent as 'M' marks in the audio stream; measure the speaker delay.
4. Open: echo when using the phone's own speaker + mic (agent hears himself): delay mic reopen ~0.5 s,
   AudioTrack USAGE_VOICE_COMMUNICATION. Cloned voice sounds girly: try ElevenLabs Voice Remix / Voice Design.

## Working with the user

- Flash the board and install the app as soon as a change builds; no need to ask. Check visual changes in
  the PC preview first.
- Discuss design (what he should feel / look like) before big changes; the user gives references.
- Explain in plain words; the user is not a native English speaker.

## Rules

- **Never put real keys or passwords in tracked files.** `include/secrets.h` and
  `src/amap_companion_html.h` are git-ignored. Old git history (branch `esp32-character-twin`, repo
  `oled-animation`) contains old keys; the current repo (`twin` remote:
  github.com/younes-makhchan/esp32-lanyangyang-digital-twin, branch `twin-main` -> `main`) does not.
- `lv_conf.h` exists in `src/` and `include/`; keep them identical.
- Every LVGL call from outside the LVGL task goes inside `rootmaker_display_lock()` / `_unlock()`.
- Big buffers go to PSRAM (`heap_caps_malloc(..., MALLOC_CAP_SPIRAM)`); LVGL draw buffers stay internal.
