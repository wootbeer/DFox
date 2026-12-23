# Building DFox

The game is C with CMake. SDL3 is built from source automatically (static,
so the game needs no extra DLLs) unless an installed SDL3 is found.

You need your own `DESCENT.HOG` and `DESCENT.PIG` (registered v1.5, e.g. the
GOG version). SHA-1:

- `DESCENT.HOG` 4d6fb40e943f92574aba2c9fc1574330de89905b
- `DESCENT.PIG` 53f6453d5a836cf660c6dcca0f636d46a28ee20c

## Windows (MSYS2 MinGW, recommended)

Install [MSYS2](https://www.msys2.org), open the **UCRT64** shell, then:

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja git
```
```bash
cd /c/dev/dfox
```
```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
```
```bash
cmake --build build
```

Visual Studio (MSVC) is not tested yet.

## Linux

```bash
sudo apt install build-essential cmake ninja-build libgl-dev libx11-dev libxext-dev
```
```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build
```

## Windows .exe from Linux

```bash
sudo apt install mingw-w64
```
```bash
cmake -S . -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake -DCMAKE_BUILD_TYPE=Release && cmake --build build-win
```

Offline, point at an SDL3 checkout instead of downloading it:
`-DDFOX_SDL3_SOURCE=/path/to/SDL`.

## Android

The `android` folder is a small Gradle project around the same C code:
SDL's own activity runs it as `libmain.so`, a first-run screen imports the
game files with the system folder picker (from Descent GX), and music plays
through Android's MIDI player. Needs the Android SDK with NDK
27.3.13750724 and CMake 3.22.1 (Android Studio installs them), and JDK 17+.

```bash
cd android
```
```bash
./gradlew assembleDebug
```

The APK is `android/app/build/outputs/apk/debug/DFox-0.1-debug.apk`. It is
signed with `android/dfox-debug.keystore` (in git, password `android`) so
every build installs over the last one and keeps pilots and saves. For your
own release key, put `storeFile`, `storePassword`, `keyAlias` and
`keyPassword` in `android/keystore.properties` (git-ignored).

Offline: `./gradlew assembleDebug -Pdfox.sdl3Source=/path/to/SDL` (an SDL
3.2.24 checkout). For old 32-bit phones add `armeabi-v7a` to `dfox.abis` in
`android/gradle.properties`.

On the phone: open DFox, **Choose folder**, pick the folder with
`DESCENT.HOG` and `DESCENT.PIG`; they are copied into the app and the game
starts. It plays with a gamepad (the same buttons as on PC, see below);
touching the screen works like the mouse (tap to select in menus, touch to
aim and fire in flight). Back is Esc. The log is in the app's files
(`adb logcat -s DFox` shows it live).

## Running

Put `DESCENT.HOG` and `DESCENT.PIG` next to `dfox.exe` (or in a `data`
folder beside it), or pass `-data <folder>`. The game is portable:
pilots, saves, `descent.cfg`, high scores, add-on missions and `dfox.log`
all live next to `dfox.exe`, wherever the data is. Nothing is written
anywhere else.

| Option | |
|---|---|
| `-data <dir>` | game data folder |
| `-width <w> -height <h>` | window / game resolution (default 1280x960) |
| `-fullscreen` | borderless fullscreen at desktop resolution |
| `-novsync` | don't wait for vertical sync |
| `-level <n>` | straight into level n: no logos, pilot picker or main menu |
| `-pilot <name>` | with `-level`: the pilot to use (made if new; default `dfox`) |
| `-skill <0-4>` | with `-level`: difficulty (default: the pilot's) |
| `-nobriefing` | skip the briefing screens |
| `-firstperson` | original first-person Descent instead of the rails |
| `-notunnel` | rails through the original mine instead of the straight tunnel |
| `-nosetpieces` | robots stay where the level put them (no flying in) |
| `-nofog` | no darkness at the far end of the tunnel |
| `-nomouseflight` | first person only: mouse doesn't steer the ship |

Plus Descent's own switches (`-nosound`, `-nomusic`, ...).

## Controls

On rails (the default) the ship flies along the level by itself.

| Keyboard / mouse | Gamepad | Action |
|---|---|---|
| W A S D, arrows | left stick | slide up / left / down / right in the tunnel |
| mouse | right stick | move the crosshair (shots go where it points) |
| left button / Ctrl | RT | fire primary |
| right button / Space | LT | fire secondary |
| E or Shift / Q | RB / LB | boost / brake (they share the gauge at the bottom) |
| 1–5, 6–0 | Y, D-pad ← → / B | primary / secondary weapon |
| F | A | flare |
| B | X | drop bomb |
| Tab | Back | automap |
| Esc | Start | game menu |
| Print Screen | | screenshot (`screen000.bmp`… next to `dfox.exe`) |

On a gamepad the crosshair drifts back to straight ahead when the right
stick is let go. Options has Invert up / down, Aim assist (shots go for the
robot under the crosshair) and Show the track ahead.

How the rails work (keys, doors, the reactor, robots behind the ship) is in
[`docs/PLAN.md`](docs/PLAN.md).

In menus the gamepad's D-pad or left stick moves, A selects and B goes
back. Gamepads can be plugged in at any time. Options → Gamepad Buttons
rebinds every flight button and trigger: pick an action and press the
button for it (the one it had stays as a second; Esc clears it). The layout
is saved in gamepad.txt next to the pilots.

Abort Game (Esc menu) goes back to the main menu. Quit and the window's
close button ask first, with the game's own Yes / No box.

Single player only: the menus have no Multiplayer or View Demo.

With `-firstperson` all of Descent's default controls work as before
(Options → Customize), and the mouse is captured and steers.

## Testing hooks

Environment variables for automated runs (headless with `xvfb-run`):
`DFOX_SHOT_SECS=<s>` saves a frame every s seconds, `DFOX_QUIT_SECS=<s>`
quits after s seconds, `DFOX_AUTOFIRE=1` holds the trigger, `DFOX_PEDAL=1` boosts and
brakes in turn, `DFOX_SLIDE=1`
weaves the ship about, `DFOX_RAILS_LOG=1` logs the ship's place on the track
every 2 seconds, `DFOX_GOD=1` keeps the shields full. The autofire bot
also puts the crosshair on the nearest robot in view (the reactor or boss
first), so `DFOX_AUTOFIRE=1 DFOX_GOD=1` flies a level hands-off; the log
says `level N finished` when it is done.

`DFOX_TRACK_DUMP=<folder>` writes the level's track to
`<folder>/trackNN.json`, and `tools/trackmap.py <folder> -o tracks.html`
draws every dumped track over its mine, from above and from the side. The
page holds mine outlines from the game data, so keep it to yourself.

## If it closes on start

The game writes `dfox.log` next to `dfox.exe` on every run: the command
line, the data folder, the OpenGL driver, how far it got (first frame,
level start) and any error. Fatal errors show a message box, and a crash
also writes `dfox-crash.txt` with the crash address. The address maps to a
function with `nm -n dfox.exe` on the same build.
