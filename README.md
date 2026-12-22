# DFox

Descent on Rails: the Descent 1 levels as a third-person, Star Fox-style
on-rails shooter (PC; Android build included).

Each level is rebuilt when it starts as one long, mostly straight tunnel:
the rooms on the way from the start past the key rooms to the reactor and
out to the exit, one after another, each with its own size, textures and
lighting, and the robots, hostages and pickups that were in it. The ship
flies it by itself; you slide it around the tunnel to dodge and aim a free
crosshair to shoot. It stops in front of the reactor until it is destroyed,
then races on to the exit. Keys and doors are gone, and robots you have
flown past hold their fire and vanish.

The level's own robots come at you Star Fox style: some fly up from behind
the ship and pull into a V ahead of it, some rush in from far down the
tunnel, some appear at the far wall or the ceiling and swoop to their
places, and a few wait where they were. Where a room had a pillar or a
ledge right by the way through, it stands out of the tunnel wall as an
obstacle.

- [`docs/PLAN.md`](docs/PLAN.md): how the track and the rails work, and milestones
- [`BUILDING.md`](BUILDING.md): build and run on Windows / Linux / Android, controls
- [`engine/`](engine): the original Descent 1 source, via the Descent-Android
  port, with parts of Descent GX (fixed-step game loop, third-person camera)
- [`platform/sdl3`](platform/sdl3): the PC layer (SDL3 window, input, sound;
  OpenGL rendering), from D2D

Game data (`DESCENT.HOG`, `DESCENT.PIG`) is not included; bring your own copy.
