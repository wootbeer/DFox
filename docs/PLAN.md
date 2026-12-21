# DFox: Descent on Rails: plan

## Goal

Play the original Descent 1 levels as a third-person, Star Fox-style
on-rails shooter on PC (and Android), with every level still finishable and
still recognisable.

## Approach: keep the 3D level, put the ship on a track through it

As in D2D (Descent as a top-down game), the levels are not redrawn:
Descent's own mine, collision, robots and triggers stay. What changes is how
the ship moves, the camera, and a few level rules.

- **Tunnel:** when a level loads (`engine/main/tunnel.c`) it is rebuilt as
  one long tunnel, using the original mine as the blueprint. The route goes
  through the segment graph (doors counted as open, keys ignored): player
  start, then each key's room (blue, red, gold), with every hostage slotted
  in where it adds the least flying, then the reactor (or the boss), then
  the exit. Each segment is kept the first time the route reaches it, so the
  trips back out of dead ends and the doubling back after the reactor drop
  out. Each kept segment becomes one slice of the tunnel, as long as the
  route through it. Rays from it to the room's walls give the slice its
  width and height (rooms wide, corridors narrow) and the texture and light
  of each wall. The tunnel runs straight and bends only where the original
  turns hard: 22.5 degrees at a time over a long arc, never more than 22.5
  off its first heading, so no bend sums past 45 (climbs and drops: 12).
  Robots, pickups, hostages, energy centres and matcens go into the slice
  of the segment they were in, or the nearest one on the route, at the same
  place across it as far as it fits. The reactor stands on the floor of a
  slice tall enough to fly over it. Matcen triggers sit where the route
  crossed them; the exit door and the exit tunnel behind it come last.
  `-notunnel` keeps the original mine, with a track laid through it.
- **Track:** the tunnel's middle, sampled every 2 units with a frame
  (forward / up / right) and the free room around it.
- **Movement:** forward speed is automatic (E / Q, RB / LB: faster /
  slower; never backwards). The player slides the ship up, down, left and
  right inside the tunnel's cross-section.
- **Aiming:** a crosshair independent of the ship: the mouse puts it
  anywhere on screen, the right stick pushes it (it drifts back to straight
  ahead when let go). Shots go where it points; with aim assist on, at the
  robot it is on.
- **Camera:** behind and above the ship, looking along the track (Descent
  GX's third person: the eye kept out of the walls). The view's up follows
  the world's up wherever the track isn't climbing steeply, so it doesn't
  roll.
- **Keys and doors:** keys are removed (lying about or carried by robots).
  Doors need no key and open by themselves as the ship comes; the reactor's
  own locks stay until it is destroyed. Force fields on the track are gone;
  breakable walls on it break as the ship reaches them, if not shot first.
- **Robots:** in their own rooms with their own AI. They only shoot from
  well ahead of the ship (at least 20 units, within 60 degrees of straight
  ahead): level with it or behind it they hold their fire. Once fully behind
  the ship and out of the camera's sight they vanish without a score.
- **Pickups:** powerups and hostages near the track ahead drift into the
  ship, since it can't turn to get them.
- **Set pieces:** the ship stops in front of the reactor or boss ("Destroy
  the reactor!"), at the last point of the track with a clear line of fire
  to it, until it is destroyed (a boss only teleports to places in view of
  that point); then it flies on to the exit at whatever speed the countdown
  needs. Matcens (ambush waves) fire through the level's own triggers as the
  ship flies through them.
- **Death:** the ship comes back on the track 120 units behind where it
  blew up.

## From Descent GX

Descent GX (`wootbeer/Descent-GX`, Android) has the newest version of the
shared Descent 1 code. Taken from it so far:

- `gxframe.c`: the game's logic at a fixed 60 steps a second, frames in
  between drawn with every object on its way (steady speed on the track at
  any frame rate, smooth on 120/144 Hz screens).
- The third-person camera (`gx_chase_eye()` in `gxrules.c`), as the
  base of `rails_camera()`.
- The launcher's straight-into-a-level start (`gxlaunch.c`), as
  `dfoxlaunch.c` (`-level`, `-pilot`, `-skill`, `-nobriefing`).

Not taken: its renderer (`gxr`, OpenGL ES 3 post-processing), launcher UI,
mutators, contracts, armory, achievements, quickhacks: extra features, and
Android-only.

## Milestones

1. ~~Engine on PC~~ (from D2D: SDL3 + OpenGL, Windows / Linux / Android).
2. ~~Track builder and rails flight; level 1 plays start to exit on its own
   with only the trigger held.~~
3. ~~Every level: the track builds, reaches the reactor and the exit, and a
   hands-off run (auto-fire) finishes it. Boss levels (7, 27).~~ All 27
   levels and the 3 secret levels, 1–4 minutes each.
4. Set pieces: doors closing behind the ship, scripted ambushes at matcens,
   a boost / brake meter, hit flash and screen shake.
5. ~~Track report: maps of every level with its track~~
   (`DFOX_TRACK_DUMP` + `tools/trackmap.py`).
6. Android touch layout for rails (left thumb slides, right thumb aims).

## Open questions

- Secret levels and secret exits: the track ignores them for now.
- Route choice: today the shortest way between waypoints (keys, hostages);
  maybe also big rooms, energy centres and matcens, to show more of each
  level.
- Speed and difficulty per level (a slower track on Trainee).
