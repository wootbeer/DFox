# engine/

The original Descent 1 source (v1.5, Parallax Software, 1994–1996), as made
portable by the Descent-Android port (`wootbeer/Descent-Android`, itself
forked from Devin Tuchsen's Descent Mobile).

## Why not the raw 1995 source

The 1995 release builds only with Watcom C for DOS: the texture mappers and
fixed-point maths are x86 assembly, and video, sound, timer, keyboard and
network talk to DOS and the hardware directly. The Android port already did
that groundwork while keeping the game code itself as Parallax wrote it:

- assembly replaced with C (`fix/`, `texmap/`, `2d/`), 64-bit safe
- DOS hardware layers (`io/`) reduced to plain C state the platform feeds
- an OpenGL ES 1 renderer (`2d/ogles`, `3d/ogles`, `texmap/ogles`)
- HMP music → MIDI conversion (`main/hmp.c`, from d1x)
- add-on mission packs, a bigger HOG table, many bug fixes

So `engine/` is that code, and `platform/sdl3` replaces the Android-only
parts (Java/JNI glue, EGL, OpenSL ES audio, touch controls) for PC.

## Changes made here for PC (all behind `DFOX_SDL3`)

| File | Change |
|---|---|
| `io/timer.c` | SDL clock (portable to Windows); pumps window events, since every wait loop reads the timer |
| `io/key.c` | `key_to_ascii()` uses the DOS scancode tables again (Android injects ASCII) |
| `2d/gr.c`, `main/game.c`, `lib/hmp.h` | skip the iOS-only CoreGraphics / AudioToolbox includes |
| `misc/error.c` | log fatal errors to stderr instead of Android's log |
| `main/hmp.c` | `#include <stdint.h>` |
| `fix/fix.c` | `int64_t` instead of glibc's `__int64_t` (Windows) |
| `main/CMakeLists.txt` | no `android/` subfolder; adds `rails.c`, `gxframe.c`, `dfoxlaunch.c` |
| `main/rails.c`, `lib/rails.h` | **DFox:** the rail track (built when a level starts) and on-rails flight, camera, crosshair, doors, robots behind the ship |
| `main/render.c` | **DFox:** the camera behind the ship on the track (`rails_camera()`), as Descent GX's third person; the ship is drawn too |
| `main/controls.c`, `main/kconfig.c` | **DFox:** rails flight replaces `read_flying_controls()`; turning, reverse, cruise and rear view zeroed |
| `main/object.c` | **DFox:** draw the player's own ship (third person); a death puts the ship back on the track |
| `main/ai.c` | **DFox:** robots behind the ship hold fire |
| `main/gxframe.c`, `lib/gxframe.h`, `main/game.c`, `main/gameseq.c` | **From Descent GX:** the game's logic at 60 steps a second, frames between steps drawn with everything on its way (`GameLoop()` split into `game_loop_render()` / `game_loop_step()`) |
| `main/dfoxlaunch.c`, `main/inferno.c`, `main/gameseq.c` | **DFox:** `-level`, `-pilot`, `-skill`, `-nobriefing`: straight into a level (after Descent GX's launcher mode) |
| `main/inferno.c` | **DFox:** no DOS `FILES=` check (it opened `/dev/random`, which Windows lacks); Quit skips the Android outro screen |
| `main/menu.c` | **DFox:** single-player menus: no Multiplayer, View Demo or auto-demo; Options is sound, brightness and video only (Android gamepad/touch/gyro/mission-picker items removed) |
| `main/gauges.c`, `main/game.c` | **DFox:** the rails crosshair instead of the centre reticle; full-screen HUD by default, no cockpit art |
| `main/game.c` | **DFox:** Print Screen saves the OpenGL frame (`platform_save_screenshot`); the original copied the screen canvas, which has no pixels here, and crashed |
| `main/laser.c` | **DFox:** player shots go where the crosshair points, or at the robot it is on (`rails_aim`) |
| `main/fuelcen.c` | **DFox:** energy center sound plays 4×/s (as in Descent 2), not every frame |
| `main/menu.c`, `main/game.c` | **DFox:** Quit asks first; Shift+Esc no longer quits instantly; Show Level Timer option; settings saved on leaving Options |
| `main/gauges.c`, `main/config.c` | **DFox:** level timer only when Show Level Timer is on (`ShowLevelTimer` in descent.cfg); no texture-cache KB readout |
| `main/titles.c` | **DFox:** logo screens skip on any key or button, no fades |

The Android build is unaffected by these.

## Licence

Parallax licence: free for non-commercial use only. See `COPYING` and `GPL-3`.
Game data (`DESCENT.HOG`, `DESCENT.PIG`) is not included.
