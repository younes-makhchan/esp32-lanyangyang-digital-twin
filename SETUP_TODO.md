# Setup to-do list (new machine, Windows) — for Claude

Work through this list top to bottom on a fresh clone. Tick each box (`[x]`) in this file as it is done,
so the next session knows where we are. **Ask the user** for anything marked 👤 (keys, passwords, files
only they have); never invent keys, never print them, never put them in a tracked file.

Explain to the user in plain, simple English (not a native speaker). Run things yourself; ask only when
a step needs the user's hands (USB cable, phone screen, a password).

Repo: `https://github.com/younes-makhchan/esp32-lanyangyang-digital-twin` (branch `main`; on the old PC it
was the local branch `twin-main` pushed with `git push twin twin-main:main`).

---

## 1. Tools on the PC

- [ ] **Git** (`git --version`). If missing: `winget install Git.Git`.
- [ ] **Python 3.11 or newer** (`python --version`). If missing: `winget install Python.Python.3.12`.
      (3.12 recommended: `scripts/get_models.py` unpacks with `tarfile(..., filter='data')`.)
- [ ] **PlatformIO**: either VS Code + the PlatformIO extension, or `pip install platformio` (then `pio`
      is on PATH). Check: `pio --version`. The first board build downloads the ESP32 toolchain (~1 GB, slow).
- [ ] **JDK 17** (the app needs 17: `build.gradle` jvmTarget 17; Gradle 8.7 comes with the wrapper).
      Easiest: install **Android Studio** (it brings a JDK 17 and the SDK). Else `winget install
      Microsoft.OpenJDK.17`. Check: `java -version`.
- [ ] **Android SDK** with platform 34 and platform-tools (Android Studio: SDK Manager). `adb` is in
      `%LOCALAPPDATA%\Android\Sdk\platform-tools`: add it to PATH. Check: `adb version`.
- [ ] **ffmpeg** (only for `scripts/story_voice.py`, the cake story voice): `winget install Gyan.FFmpeg`.
- [ ] **make + g++** (only for the PC preview `tools/preview`, very useful to check animations before
      flashing): MSYS2 (`pacman -S make mingw-w64-ucrt-x86_64-gcc`) or WSL. May need small Makefile fixes on
      Windows (it was only used on Linux): try `make` and fix what breaks.

## 2. The code

- [ ] `git clone https://github.com/younes-makhchan/esp32-lanyangyang-digital-twin.git` and `cd` into it.
- [ ] Python tools: `python -m venv venv` then `venv\Scripts\pip install -r requirements.txt`.
      (Not needed to build the board or the app: their generated files are in git. Needed for the model
      scripts, the story voice and the laptop window.)

## 3. Secrets and local files (not in git)

- [ ] 👤 **`include\secrets.h`**: copy `include\secrets.example.h` to `include\secrets.h`, then ask the user
      for: `WIFI_SSID` / `WIFI_PASSWORD` (the phone hotspot), `ELEVENLABS_AGENT_ID` (`agent_...`),
      `ELEVENLABS_API_KEY` (`sk_...`). Easiest: the user copies their old `secrets.h` from the old PC.
      Both the board and the app read this one file. It is git-ignored: check with
      `git check-ignore include/secrets.h` (must print the path).
- [ ] **`sheep-app\local.properties`** (git-ignored), one line with the SDK path, e.g.
      `sdk.dir=C\:\\Users\\<user>\\AppData\\Local\\Android\\Sdk`.

## 4. The board (RootMaker ESP32-S3 + Yoke Voice)

- [ ] 👤 Board on USB. It shows up as a COM port (CH343 USB-serial; on Linux it was `/dev/ttyACM1` next to
      the phone on ttyACM0). `pio device list` to find it. If Windows does not see it: install the CH343
      (WCH) driver.
- [ ] Build: `pio run -e rootmaker` (expect RAM ~22.6%, Flash ~46%).
      `scripts/ensure_ryzobee_symlinks.py` (pre-script) only fixes header case on Linux; if it fails on
      Windows (symlinks), make it skip on Windows rather than removing it.
- [ ] Flash: `pio run -e rootmaker -t upload --upload-port COMx`. "Multiple access on port": something else
      holds the port (a serial monitor): close it.
- [ ] 👤 After flashing, **unplug and replug the board** (the voice chip needs a power cycle).
- [ ] Serial log: `pio device monitor -b 115200 -p COMx` (opening the port resets the board; only `log_i`
      lines show; every 10 s `[sheep] N fps ...`, about 10 fps is normal).

## 5. The phone app (`sheep-app`, Samsung phone)

- [ ] 👤 Phone on USB, USB debugging on, accept the PC's key on the phone. `adb devices` shows it.
- [ ] Build + tests: `cd sheep-app` then `gradlew.bat assembleDebug testDebugUnitTest` (must end without
      errors). The sherpa library `app\libs\sherpa-onnx-2.0.1.aar` is in git; the keys come from
      `include\secrets.h` at build time.
- [ ] Install + start: `adb install -r app\build\outputs\apk\debug\app-debug.apk` then
      `adb shell monkey -p com.charactertwin.sheep -c android.intent.category.LAUNCHER 1`.
- [ ] Optional, FAST TURN (phone speech recognition, off by default): `venv\Scripts\python
      scripts\get_models.py --phone` (downloads the 134 MB model from the official sherpa-onnx release
      and copies it to the phone; open the app once first).

## 6. Check that everything talks

- [ ] 👤 Phone hotspot on (the name / password in `secrets.h`). On the board's home page press **开始**:
      the app's top line turns from "Sheep offline" to connected.
- [ ] 🍰 **Cake mode** (no ElevenLabs needed): opens a black screen, he says his 3 lines on the phone's
      speaker, tilt the phone forward → the cake slides off the top → it falls on the board, he eats it.
- [ ] 👤 **Talk to Lan Yangyang** (uses ElevenLabs credits: **the user tries it, not Claude**).
      If it says the key is refused (401): the key in `secrets.h` is wrong / expired.

## 7. ElevenLabs dashboard (not code, the user's account)

- [ ] 👤 The agent's system prompt = the whole of `sheep-app\system_prompt.md`; first message and settings
      in `sheep-app\agent_prompt.md`; audio PCM 16000 Hz in and out; expressive mode on. Remind the user
      to paste the file again after every prompt change.

## 8. Rules to remember on this machine

- Never call ElevenLabs from scripts or tests (costs credits). The user tries the agent. One exception was
  made once (the cake story lines, 2026-12-19, saved in `models/story/`); ask again before any new call.
- Never commit `include/secrets.h`, `local.properties`, `conversations/` (a child's words, private),
  `image.png`-style screenshots, or `.claude/`.
- Commits: end the message with the attribution lines from the session's system reminder.
- The laptop window `tools/sim/sheep_sim.py` uses `arecord` / `aplay` (Linux only): it does not run on
  Windows yet. Porting it (e.g. `sounddevice`) is an open task, only if the user wants it.

When every box is ticked, tell the user in a few plain lines what works, and what (if anything) does not.
