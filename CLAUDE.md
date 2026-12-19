# CLAUDE.md

Guidance for Claude Code in this repository. **New machine? Work through `SETUP_TODO.md` first** (a
step-by-step setup checklist for Windows; tick the boxes as you go). Last updated 2026-12-19 (on the Linux
PC, before the move to Windows).

## What this is

**懒羊羊 (Lan Yangyang) digital twin**: the lazy little sheep from *喜羊羊与灰太狼*, alive on a small screen,
that a child (3-10) can talk to. Personal, non-commercial fan project.

- **Board:** Ryzobee **RootMaker** (ESP32-S3, 16 MB flash, PSRAM, 240x240 touch LCD) + **Yoke Voice** module
  (CI1302 chip: microphone + speaker, Opus over UART). Firmware: PlatformIO, Arduino framework, env `rootmaker`.
  It renders a 3D sheep (own software renderer) and acts: states, emotions, actions, drives (sleepy, hungry,
  bored, fear, joy), face pictures.
- **Phone app** (`sheep-app/`, Android, Kotlin, package `com.charactertwin.sheep`, label "Lan Yangyang"):
  connects to an **ElevenLabs Conversational AI agent** (persona, LLM, voice) over WebSocket and bridges the
  board's mic/speaker to it. The agent moves the sheep with expressive tags in its replies (`[happy]`...).
  The app also has a **🎬 Studio** screen to play every state / phase / body move on the
  sheep and keep notes per item, and a **🍰 Cake mode** (tilt the phone, the cake falls on the board).
- **Link:** the board joins the phone's **hotspot** after 开始 is pressed on its home screen; the app listens
  on TCP 17380 (was 8080 until 2026-12-18: the phone's com.ryzobee.localtranslate app takes 8080) (JSON lines: state, emotion, actions, mic, hush...) and 17381 (audio frames B/P/M/F up,
  T/M/D down). See `src/phone_link.cpp`, `src/voice.cpp`, `SheepLink.kt`, `SheepAudio.kt`.

## Before you start (new machine)

Follow **`SETUP_TODO.md`** (tools, clone, secrets, board, app, checks, rules). In short: `include/secrets.h`
(👤 the user's keys, git-ignored, from `include/secrets.example.h`) is the only file to bring by hand;
`sheep-app/local.properties` is made fresh with the SDK path; everything else is in git or downloaded by
`scripts/get_models.py`. Generated files (models, cake data, voice lines) are committed, so building the
board and the app needs no Python. The laptop window (`tools/sim/sheep_sim.py`) is Linux only for now
(`arecord` / `aplay`).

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
venv\Scripts\python scripts/glb_to_model.py models/Meshy_AI_Sheep_Child_20261109_character.glb --tris 5500 --name sheep_mdl --face models/Meshy_AI_Sheep_Child_20261109_character.face.json

# the grass cake (models/dangao.glb, Meshy) -> src/cake_data.c (flat colours, bites precomputed):
venv/bin/python scripts/cake_to_model.py models/dangao.glb
# the same cake as pictures for the app's cake mode (24 angles, transparent) -> res/drawable-nodpi/cake_sheet.webp:
venv/bin/python scripts/cake_sprites.py models/dangao.glb
# the cake story voice (cached lines; never calls ElevenLabs for a line already in models/story/):
venv/bin/python scripts/story_voice.py            # --voice edge (default) | eleven; writes cake_story.h + CakeStoryTimes.kt
# big downloads not in git (the FAST TURN speech model), --phone also copies it to the phone:
venv/bin/python scripts/get_models.py --phone

# laptop window (the board's sheep + a brain, laptop mic/speaker); see tools/sim/sheep_sim.py
venv/bin/python tools/sim/sheep_sim.py    # the ElevenLabs agent (default); --brain local = Ollama + sherpa + Edge voice
#   IPv4 is forced first: IPv6 is broken on this network. (Gemini brains removed 2026-12-14.)
#   --brain off: no brain, never connects (use it for every test you run yourself; ElevenLabs costs credits)

# PC preview: frames of a scene (seconds fps events...), see tools/preview/preview.cpp for events
cd tools/preview && make clean && make && ./preview out 4 4 0.2:act=wave 2:emo=happy:0.95 3:face=4.1.6
#   (make clean after changing a header: the Makefile does not track them; set=<ch>:<v> holds a pose channel)
#   PREVIEW_BG=07E0 renders on green (shows holes in the mesh)
```

## Code map

- `src/main.cpp` board init, loop; `phone_link_start()` / `voice_start()` run once after 开始 on the home page.
- `src/launcher.cpp` home page: sheep face, "懒羊羊", big 开始 button, brightness sun, battery.
- `src/sheep.cpp` the sheep screen (canvas, overlays, name tables for actions/reactions, demo scenes).
- `src/character/` pure C character core: `character.c` (phases, emotions + intensity -> body clips, `ch_feel()` the agent's state list,
  reactions, drives, idle life, blinking, lip movement, **the final face pictures** in `face()`),
  `expr.c` (**expressions**: named faces from `reactions/` = eye + brow + rest mouth + talking mouths +
  gesture; the mood gives weighted candidates, he re-picks every few seconds), `clips.c` (keyframed action
  clips; clips may force pictures with `CH_EYE_PIC/CH_BROW_PIC/CH_MOUTH_PIC`), `pose.h` (also `FACE_*`).
- `src/sheep_model.cpp` pose -> bones + face pictures (copies the eye / brow / mouth texture patches the
  core picked; `sheep_model_force_face()` for tests), extra parts (snot bubble, tears, sweat, drool, **palms**).
- `src/render3d.cpp` software 3D renderer; `src/model_data.*` generated model (committed).
- `scripts/glb_to_model.py` GLB -> C model: decimation, rig repair (arms freed from wool, ears, jaw),
  **paints the face picture variants** (EYE_/BROW_/MOUTH_VARIANTS) and measures the palms.
- `src/voice.cpp` Yoke Voice: mic Opus up, PCM down to the speaker, loudness -> mouth, marks.
- `sheep-app/.../`: `MainActivity` (chat UI), `AgentChat` (conversation controller + tags + the cake
  given in words), `Agent` (ElevenLabs WebSocket), `StudioPanel`, `SheepLink` / `SheepAudio`,
  `SheepMic` / `SheepVoice`, `PhoneMic` / `PhoneSpeaker`, `Mind` (drives copy + keyword reactions),
  `LocalEars` (FAST TURN), `CakeMode` (tilt screen), `CakeStory` + `CakeStoryTimes` (the cake story voice).
- Cake files: `src/cake_data.*` (board mesh, from `scripts/cake_to_model.py`), `src/character/cake_story.h`
  (story scene times, from `scripts/story_voice.py`), `res/drawable-nodpi/cake_sheet.webp` (app pictures,
  `scripts/cake_sprites.py`), `res/raw/story_*.pcm` (voice), `models/story/` (cached voice lines).
- `reactions/` the user's screenshots from the cartoon, one folder per expression (angry, happy, talking,
  idle-listening, scream, sad, sad-pain, upset, shocked, bored, confused, teeth), files named by what they
  show (e.g. `talking/08-grin-thumbs-up.png`): the reference for faces.
- Legacy, not built: `src_backup_idf/`, demo folders. (The old `android/` app was removed from git.)

## Design decisions so far (keep them)

- **States come from expressive tags** (2026-12-14): the agent writes `[happy]`, `[hungry]`... before a
  sentence (ElevenLabs expressive mode on; prompt "# 样子标签"); no `set_state` tool any more (still
  accepted if called). App `AgentChat.readTags` / window `read_tags` take the tags out of the shown text and
  send each state (`"feel"`) when he reaches it: characters before it / `SPEAK_CPS` 4.5, from his first
  sound (`TagsTest`). Never test against ElevenLabs from scripts (costs credits): the user tries it.
- **One list of states for the agent** (2026-12-13): `set_state` with 12 names (`calm happy laughing
  excited curious confused surprised crying scared furious sleepy hungry`; shy, proud, sad, terrified,
  grumpy removed 2026-12-13),
  no intensity: the strength is in the name. Every state fades back to calm in 4-6 s (2026-12-14, simple on
  purpose: no levels over time, no halving at listen); the agent calls set_state again for the next reply. The board owns the meaning (`ch_feel()` table in
  `character.c`: emotion + level + its own moment / face); app, window and studio only send the name
  (link key `"feel"`). Gestures (`do_action`) and the old `set_emotion` are off (old
  text removed 2026-12-14; the app still maps an old `set_emotion` call to a state).
  The conversation **phase** (idle/listen/think/talk, link key `"s"`) is automatic, set by the app. Removed
  2026-12-13: the sleep and happy phases and `go_to_sleep` (he never sleeps; very sleepy he just yawns).
  Everything else is automatic body life. Removed for good: disgust, chin-tap, flinch, point, doze.
- **Moves have a priority** (2026-12-13, `play_p()` in `character.c`): his own moves (alone, gestures,
  think) < the agent's state and anything asked for < the cake scene. A higher one replaces a lower one with
  a 0.25 s crossfade; listen / talk end only his own moves. Every state (not calm) fades out a playing alone move at once (`ch_feel` -> `end_own_move`); while it shows, the drives draw nothing on him (no hunger drool, fear face, sleepy lids) and he does no alone
  moves or calls at all; they come back when it has faded. What he did alone (last 3 min) is a diary
  (`ch_alone_deeds`), sent in the ping (`"did"`) and told to the agent at the start of a chat
  (`Mind.DEEDS`, same words in the window; `DeedsTest` keeps board, app and window in step).
- **Listening** (2026-12-13, `listening()` + `ch_hear/ch_cue/ch_heard` in `character.c`): no sound-wave icon;
  he follows the child's voice level (link `"ear"`, the app's `Ear` from the mic PCM, gated by the agent's
  VAD): leans in, ears up, nods at the child's pauses (the old 0.7 s timer nod is gone); a soft voice for
  1.5 s -> `cup-ear` once per turn; nobody talks 4 s -> leans in, brows up; 10 s -> patient sway. The
  child's partial words -> soft whole-body cues (`"cue"`, `Mind.LISTEN_CUES` = window `LISTEN_CUES`,
  `ListenCuesTest`): `cue-*` clips ~1.5 s + face held 3 s, never the emotion. Final words -> `"heard"`
  ("got it" nod). All `PRIO_OWN`: the agent's state wins. The old strong listening reactions are gone.
- **Streaming** (2026-12-14): the mic always goes to the agent, also while he talks, so the child can
  interrupt him (phone mic: voice-call echo cancelling, phone speaker USAGE_VOICE_COMMUNICATION; window:
  use headphones). Exception: the sheep's voice chip is half-duplex (`voice.cpp`: recording stops playback),
  so with the sheep's mic the mic goes off while he talks; tap to interrupt. Interrupted replies: audio with
  `event_id` <= the interrupted reply is dropped (app `dropId`, window `drop_id`). Timing per reply: window
  log `[timing]`, logcat `AgentChat timing:`. Window message handling: `Chat.on_message`, tested offline by
  `tools/sim/test_stream.py`.
- **One living soul** (2026-12-14, `character.c`): states hold while he talks and fade 4-6 s after;
  feelings melt into each other (`EMO_BLEND_S` 0.5 s, strength glides); the body has weight
  (`body_weight()`: a damped spring per joint after the layers, ears/tail looser; breathing, blinks, mouth,
  nods stay quick); a new face waits for a blink (`ex_shown`, max 0.3 s; peaks change at once); moves fade
  eased (`ACT_FADE_S` 0.25, `XFADE_S` 0.45); a state shows at least `STATE_MIN_S` 1.5 s; a small breath in
  before a new state. Measured on a scripted scene: biggest frame jumps 14.4 -> 7.3. Tags of a reply cut off
  by an interruption are ignored (window + app).
  Also (A-C): **the mouth always talks** (while his voice is on, `speak_w` takes the mouth from any clip;
  the clip keeps body/eyes; mood mouth size >= 0.8); **feelings linger** (aftermath `res_emo`: after
  crying 10 s sad with drying tears and a sniff, scared / furious / laughing 7 s; a happy state halves a sad
  or scared aftermath = smile through tears; prompt rule "心情会延续"); **moves are never cut** (a state's
  move waits for the playing one, `pend_act`, max `STATE_WAIT_S` 2.5 s); surprise in a conversation =
  `surprise-small` (the jump only alone); excited big eyes only 0.8 s (peak). Test: `sim_channel()`.
- **The cake** (2026-12-14): Meshy model `models/dangao.glb` -> `scripts/cake_to_model.py` ->
  `src/cake_data.c` (two meshes: the cake (862 tris, bites) and the white plate (338), flat colours, 0.38
  wide, 0.8 high: his arms are short, palms can't come closer than x +-0.18 or higher than y 0.63, so
  he holds the plate's rim; `sheep_model_hands()` gives the palms, cake + plate follow them). Bites hide
  precomputed triangles (`cake_gone`, `r3d_tri_hide`), the sponge shows inside (`r3d_tri_inside`); the
  last bite is a gulp (the cake shrinks into his mouth), the empty plate stays, then is put away. The cake
  button with no conversation only plays the animation (window + app). The app's main screen has a **🍰 Cake mode** button (was Drop cake) (link key `"cake"` -> `sheep_cake()`, same as the board's BOOT button). Renderer: `r3d_flat_mesh`, `r3d_bone_apply`. Tests: `sim_hands`, `sim_points`.
  **Given in words** (2026-12-19): when the child really gives him a cake the agent ends his thank-you
  with the tag `[cake]` (prompt rules against false alarms: only a real offer now, ask "真的给我吗？" when
  unsure); the app / window drop it when his reply has finished playing (`cakeAsked` -> `talkDone`; cut off =
  no cake) and only tell the agent (`CAKE_GIVEN_NOTE`, contextual).
  **Cake mode** (2026-12-19, app `CakeMode.kt`, the 🍰 Cake mode button; no conversation needed): black
  screen, the Meshy cake (pictures from `cake_sprites.py`) slides when the phone is tilted (gravity sensor),
  turning as it goes; a finger can flick it. Off the top edge it is gone and the board's cake falls
  (link `"cake"`); sides and bottom are walls; a new cake comes after 2.2 s.
  The scene (`act_cake`, 6.2 s): catch, then excited -> happy -> excited (no standing and waiting), then
  three bites and a lick. The fall is eased out: the cake shows ~0.05 s after the link message.
  **Cake story** (2026-12-19, `CakeStory.kt`, for a video): opening cake mode (or volume-down, again)
  plays his lines 1-3 (happy, hungry, "if only a cake fell from the sky"); the cake sent stops them and
  sends link `"cake": 2` -> `ch_cake_story()` -> `act_cake_story` (~7.5 s, `clips.c`): the cake scene
  timed to `res/raw/story_cake.pcm` ("哇！青草蛋糕！真的是给我的吗？" excited, "谢谢你！" happy, then he eats
  quietly, "太好吃啦" while he licks; laughing at the end; line 2 hungry: lick, then the `hungry` move (slump, tummy wobble, drool, dreamy look up)). Voice: the free Microsoft Edge voice (user's choice; `scripts/story_voice.py`,
  default `--voice edge`); his ElevenLabs voice was tried (made once with the user's OK, kept in
  `models/story/NN.pcm`, `--voice eleven`, never ask ElevenLabs again without asking). The script places
  the lines and writes the times to `src/character/cake_story.h` (board) and `CakeStoryTimes.kt` (app), so voice and scene stay in step. Phone loud speaker (USAGE_MEDIA), his
  mouth from the loudness (`"loud"`).
  Nothing cuts a cake scene: a state's waiting move waits for its end (it cut the cake after 2.5 s).
- **Arms** (2026-12-14): Meshy left only a stub (upper arm 20 triangles, forearm 16), so stretched arms
  (yawn, wave) showed a gap between body and hand: `sheep_model.cpp` adds a skin-coloured ellipsoid tube
  on each upper arm (from inside the shoulder wool) and forearm (over the elbow), next to the palms. Check
  arm poses on green (`PREVIEW_BG=07E0`). Alone, the head follows the eyes with an eased weight (`look_w`).
- **Arms that reach** (2026-12-14, `arms_fix()` in `sheep_model.cpp`): arm ~0.20, wool torso ~0.30 deep in
  front, so hands went through the wool. Each frame, per arm, a small solver (coordinate search: upper arm
  3 angles, elbow, stretch up to 1.9x, shoulder slide forward 0.14 hidden in the wool) keeps palm and
  forearm out of the wool (`s_wool` height table) and reaches a target if there is one (the cake plate's
  rim, `s_rim`), staying close to the clip's pose (holding: prefers a soft elbow bend, not a straight stick); stretch / slide are eased; the arm tubes stretch too
  (`s_tube` bones). The cake now has its own path (tummy -> mouth) and the palms follow it. Checks:
  `sim_hands` vs the wool table over every move (0 frames inside), 4-angle sheets on green. Limit: hide /
  plead / chin hands stay on his sides (no targets yet). Cost ~0.5 ms/frame on the laptop.
- **FAST TURN** (2026-12-14, window + app, off by default, changed only when no chat is on): the device's own
  speech recognizer (sherpa-onnx zh-en streaming zipformer; window `Ears`, app `LocalEars.kt` +
  `app/libs/sherpa-onnx-2.0.1.aar`, in git) decides the end of the child's
  turn after `turn_silence` (0.4/0.6/0.8/1.0 s) and sends the words as text (`user_message`); the agent gets
  silence. Talking over him stops him locally. The app needs the model on the phone:
  `python scripts/get_models.py --phone` (downloads it if needed, then adb push).
  Without fast turn the window still shows your words live (grey) from the same recognizer.
- **Mic and speaker choice** (2026-12-18, app main screen `🎤 Auto / Sheep / Phone`, only between chats, saved):
  Auto = the sheep's when its audio link is up, else the phone's; Sheep = refuse to start without it; Phone =
  always the phone's. Independent of FAST TURN. Saved settings are applied to `AgentChat` after it is created
  (the screen is built first).
- **Eyes like the cartoon:** small black **dots** by default; big white eyes only for strong moments
  (startle, scared, food, very excited); `^ ^` for shy / lick / laugh; heavy lid over half a dot for sleepy.
- The agent never corrects a child who mishears his name (羊羊 -> 娘娘); he just answers.
- App UI text in English; agent prompt in Chinese. The "# Guardrails" section was removed from the prompt
  by the user (2026-12-14); do not add it back without asking.

## Where we are / next steps

**State on 2026-12-19** (everything below is committed and pushed, flashed on the board, installed on the
phone):

- Board: 3D sheep at ~10 fps, no screen sleep, no finger rotation (tap only), expressions / states / drives,
  the cake (normal 6.2 s scene: excited -> happy -> excited, eats; story scene for cake mode), a `hungry`
  move. Link on ports 17380 / 17381.
- App: talk to him (ElevenLabs agent with expressive tags; FAST TURN optional; mic Auto / Sheep / Phone),
  the cake given in words (`[cake]` tag), 🍰 cake mode with the tilt and the voiced cake story, 🎬 studio.
- Last checked by the user: cake mode + story (Microsoft voice, 5 lines) — asked for the hungry look, the
  story timing, the Microsoft voice over ElevenLabs's; all done. The user records videos with cake mode.

**Open / next** (ask the user which first):

1. Move to the Windows PC (`SETUP_TODO.md`); maybe port the laptop window to Windows (`sounddevice`).
2. The ElevenLabs API key was refused once (401) on 2026-12-18; the user fixed it. If talking fails again,
   the app now shows ElevenLabs' reason.
3. Paste `sheep-app/system_prompt.md` into the ElevenLabs dashboard after every prompt change (the `[cake]`
   rules were added 2026-12-19).
4. Older ideas, not started: a "Face" section in the studio to flip through every picture; syllable timing
   from ElevenLabs alignment (`audio_event.alignment`) as 'M' marks; echo with the phone's own speaker +
   mic; the cloned voice sounds a bit girly (ElevenLabs Voice Remix / Voice Design); hide / plead / chin
   hands still stay at his sides (no arm targets).

- **Speed on the board** (2026-12-18): serial log every 10 s `[sheep] N fps, us/frame (pose, transform,
  raster)` (log_i: `Serial.printf` goes to the native USB port, which is not connected; the CH343 port
  /dev/ttyACM1 shows log_i only, and opening it resets the board). Was 6 fps (127 ms); now ~10-11 fps
  (~70 ms): smaller vertex structs (`sv_t` 24 B, `mvert_t` 24 B, back faces culled in screen space), transform
  and raster split over both cores (`r3d_half` task on core 0, the band split balances itself), sheep
  decimated: the face keeps the 8000-triangle detail, the rest goes to 5500 (`--face-tris`; a plain 5500
  bent the mouth pictures). Bottleneck: the 2 MB quad PSRAM
  (vertices, pixels, the 512 texture); the z-buffer is already internal; ~31 KB internal RAM left. Animation
  dt is clamped at 0.25 s (0.1 made him play in slow motion below 10 fps). Test build that shows the sheep
  by itself: `PLATFORMIO_BUILD_FLAGS="-D SHEEP_AUTOSTART" pio run -e rootmaker -t upload`.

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
