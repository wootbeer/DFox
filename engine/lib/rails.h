/*
 * DFox: Descent on rails (engine/main/rails.c).
 *
 * The level stays the original 3D mine. At level start a track is laid
 * through it (start -> past the key rooms -> the reactor -> the exit) and the
 * ship flies along it on its own. The player only slides the ship around
 * inside the tunnel (up / down / left / right) and aims a free crosshair.
 */
#ifndef _RAILS_H
#define _RAILS_H

#include "fix.h"
#include "vecmat.h"
#include "object.h"

extern int Rails_enabled;		// 0 = original first-person game (-firstperson)
extern int Rails_draw_viewer;		// render_object() draws the Viewer too (third person)
// Options (Options menu, saved in descent.cfg)
extern int Rails_invert_y;		// up on the stick / W moves the ship down
extern int Rails_aim_assist;		// shots bend to a robot close to the crosshair
extern int Rails_show_track;		// a faint guide line along the track ahead

// The dark at the far end of the tunnel: it starts, and hides all (units)
#define RAILS_FOG_START	260
#define RAILS_FOG_END	440

int rails_active(void);
void rails_level_loaded(void);		// gameseq.c, after load_level(): lay a new track
void rails_filter_controls(void);	// end of controls_read_all(): no turning, no reverse
int rails_flying_controls(object *obj);	// read_flying_controls(): 1 = done
void rails_note_death(void);		// the player's ship just blew up
void rails_launched(object *w, vms_vector *dir);	// laser.c
void rails_aim(object *obj, vms_vector *pos, int segnum, vms_vector *dir);	// laser.c
int rails_camera(vms_vector *eye, vms_matrix *m, int *seg);	// render.c: 1 = use it
void rails_after_render(void);		// render.c, 3D view done: crosshair ray, track guide
void rails_draw_hud(void);		// gauges.c draw_hud()
int rails_robot_may_fire(object *robot);	// ai.c: 0 = it is behind the ship

// Track summary for tests and the log.
typedef struct {
	int points, legs, hold_index, exit_found, target_type;
	fix length, leg1_length;
	int segs_on_track, segs_total;
} rails_info;
void rails_get_info(rails_info *info);

// Supplied by the platform layer.
void platform_get_mouse(int *x, int *y);	// game-screen pixels
int platform_take_wheel(void);			// wheel clicks since last call
int platform_take_weapon_cycle(int secondary);	// queued gamepad weapon steps: +1, -1 or 0
// Gamepad stick 0 = left (move), 1 = right (aim): returns 1 when pushed past
// the dead zone, with x right / y down in -1..1.
int platform_gamepad_stick(int stick, float *x, float *y);
int platform_gamepad_in_use(void);		// gamepad used more recently than the mouse

// The track, for setpiece.c
fix rails_s(void);			// where the ship is along it
fix rails_speed(void);
fix rails_length(void);
int rails_target(void);			// the reactor / boss object, -1 none
void rails_frame(fix s, vms_vector *pos, vms_matrix *m, int *seg, fix *ext);
int rails_locate(vms_vector *p, int seg, fix *s, fix *x, fix *y);

// setpiece.c: the level's robots, given ways in (tunnel levels)
void setpiece_init(void);		// the track is laid, the ship on it
void setpiece_frame(void);		// each game step (rails_flying_controls)
void setpiece_move(object *obj);	// object.c, after the robot's AI
int setpiece_scripted(int objnum);	// 1 = flying its way in: not gone when behind

// tunnel.c: the level rebuilt as one straight tunnel (rails mode)
void tunnel_level_loaded(void);
int tunnel_active(void);
int tunnel_path(vms_vector *out, short *seg, int max);
int tunnel_reactor_slice(void);

#endif
