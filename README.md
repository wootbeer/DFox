# DFox

Descent on Rails: the Descent 1 levels as a third-person, Star Fox-style
on-rails shooter (PC; Android build included).

The ship flies through each original mine on a track laid through it when
the level starts: past the key rooms, to the reactor, then out to the exit.
You slide the ship around the tunnel to dodge and aim a free crosshair to
shoot. Keys and locked doors are gone, robots and pickups are where they
always were, and robots you have flown past give up.

- [`docs/PLAN.md`](docs/PLAN.md): how the track and the rails work, and milestones
- [`BUILDING.md`](BUILDING.md): build and run on Windows / Linux / Android, controls
- [`engine/`](engine): the original Descent 1 source, via the Descent-Android
  port, with parts of Descent GX (fixed-step game loop, third-person camera)
- [`platform/sdl3`](platform/sdl3): the PC layer (SDL3 window, input, sound;
  OpenGL rendering), from D2D

Game data (`DESCENT.HOG`, `DESCENT.PIG`) is not included; bring your own copy.
