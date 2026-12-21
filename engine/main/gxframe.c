/*
 * Smooth motion for Descent and Descent II: on a screen faster than 60 Hz, the game's logic at 60
 * steps a second, and the frames in between drawn with everything where it is between two steps.
 *
 * The games step their logic once per frame drawn, by the time since the last one, so on a
 * 90 or 120 Hz screen their physics and AI ran faster and differently (homing missiles turn
 * every 4th step, robots pick directions by the frame count, ...). On such a screen (GX_DISPLAY_HZ,
 * from the launcher) GameLoop() draws every frame the screen shows but runs the logic on a 60 Hz
 * grid: each step covers exactly a 60th of a second, as at a perfectly steady 60 frames a second,
 * and runs when the clock reaches its time (so the game keeps real time). The frames show each
 * object (and the eye) part of the way from where it was one step back to where it is now, by the
 * time the frame is shown. At a multiple of 60 Hz nothing is shown later than the game at 60
 * frames a second would show it; at other rates (90, 144 Hz) frames are shown half a frame later,
 * which keeps them evenly spaced.
 *
 * A 60 Hz screen, a device that can't keep up with its screen, demos, and steps after a pause or
 * a hitch get the game's own way: a step per frame drawn, by the time it took.
 *
 * The drawing sees the FrameCount of the step it shows (as it always did; robots woken by the
 * missile view and homing's view checks compare against it), and FrameTime since the last frame
 * drawn (HUD message timers, fades: they keep real time). Descent's dynamic light alternates its
 * vertices by a count of frames drawn (gx_frame_render_parity()).
 *
 * GX_SMOOTH=0 (the "Smooth motion" setting off) keeps the 60 steps but draws the newest state in
 * every frame (the launcher also asks for 60 Hz then).
 */
#include "gxframe.h"

#include <stdlib.h>
#include <string.h>

#include "game.h"
#include "gameseg.h"
#include "newdemo.h"
#include "object.h"
#include "timer.h"

#define STEP (F1_0 / 60)
// An object that moved further than this in one step went somewhere (a respawn, a teleport):
// it's shown where it is, not on the way
#define TELEPORT_DIST (F1_0 * 64)
// More off the clock than this: a pause or a hitch, and the next step starts the grid again
#define RESYNC (STEP * 3)

typedef struct {
	int signature;	// -1: nothing to go from
	vms_vector pos;
	vms_matrix orient;
	short segnum;
} Prev;

static Prev Prev_state[MAX_OBJECTS];
static struct {
	vms_vector pos;
	vms_matrix orient;
	short segnum;
	char moved;
} Saved[MAX_OBJECTS];

static int Inited = 0, Smooth = 1, Fast_display = 1;
// The game times (timer_get_fixed_seconds()) the last two steps' states stand for
static fix State_time = 0, Prev_state_time = 0;
static fix Frame_start = 0, Frame_interval = STEP / 2;	// the screen's, smoothed
static int Have_states = 0;
static int Logic_frame_count = 0, Render_frames = 0;
static fix Saved_frame_time;
static int In_step = 0, Paced_step = 0, Reset_in_step = 0, Unpaced = 0;

void gx_frame_reset(void) {
	int i;
	if (!Inited) {
		const char *s = getenv("GX_SMOOTH"), *hz = getenv("GX_DISPLAY_HZ");
		Smooth = !s || atoi(s) != 0;
		Fast_display = !hz || atof(hz) >= 66.0;
		Inited = 1;
	}
	for (i = 0; i < MAX_OBJECTS; i++) {
		Prev_state[i].signature = -1;
	}
	State_time = Prev_state_time = Frame_start = timer_get_fixed_seconds();
	Frame_interval = STEP / 2;
	Logic_frame_count = FrameCount;
	Have_states = 0;
	if (In_step) {
		Reset_in_step = 1;	// (a level loaded by the step: the next one starts afresh)
	}
}

// Steps on the 60 Hz grid now (else a step per frame, the game's own way)
static int paced(void) {
	return Fast_display && Frame_interval < STEP + STEP / 50 && Newdemo_state == ND_STATE_NORMAL;
}

// Where between the last two steps the frame being drawn now is, by when it will be shown
static fix interpolation(void) {
	fix span = State_time - Prev_state_time, shown, f, ratio;
	if (!Smooth || !Have_states || span <= 0 || !paced()) {
		return F1_0;
	}
	shown = Frame_start + Frame_interval - STEP;
	// Not a multiple of 60 Hz: half a frame later, so frames stay evenly spaced between steps
	ratio = fixdiv(STEP, Frame_interval);
	if (labs((long) (ratio - ((ratio + F1_0 / 2) & ~(F1_0 - 1)))) > F1_0 / 30) {
		shown -= Frame_interval / 2;
	}
	f = fixdiv(shown - Prev_state_time, span);
	return f < 0 ? 0 : f > F1_0 ? F1_0 : f;
}

static void lerp(vms_vector *out, const vms_vector *a, const vms_vector *b, fix t) {
	out->x = a->x + fixmul(b->x - a->x, t);
	out->y = a->y + fixmul(b->y - a->y, t);
	out->z = a->z + fixmul(b->z - a->z, t);
}

static void apply(fix t) {
	int i;
	for (i = 0; i <= Highest_object_index && i < MAX_OBJECTS; i++) {
		object *o = &Objects[i];
		Prev *p = &Prev_state[i];
		vms_vector pos;
		Saved[i].moved = 0;
		if (o->type == OBJ_NONE || p->signature != o->signature || o->segnum < 0) {
			continue;
		}
		if (vm_vec_dist_quick(&p->pos, &o->pos) > TELEPORT_DIST) {
			continue;
		}
		lerp(&pos, &p->pos, &o->pos, t);
		Saved[i].segnum = o->segnum;
		if (p->segnum != o->segnum) {
			// It went into another segment this step: only the eye is shown on the way, when the
			// point between is in the mine. Its segment stays the one it's listed in (the drawing
			// finds the eye's own from there, render_frame()): changing it would leave the object
			// in one segment's list with another segment's number -- the games check that
			// (render.c's build_object_lists()) and stop
			int seg;
			if (o != Viewer) {
				continue;
			}
			seg = find_point_seg(&pos, o->segnum);
			if (seg < 0 && p->segnum >= 0) {
				seg = find_point_seg(&pos, p->segnum);
			}
			if (seg < 0) {
				continue;
			}
		}
		Saved[i].pos = o->pos;
		Saved[i].orient = o->orient;
		Saved[i].moved = 1;
		o->pos = pos;
		{
			vms_vector f, u;
			lerp(&f, &p->orient.fvec, &Saved[i].orient.fvec, t);
			lerp(&u, &p->orient.uvec, &Saved[i].orient.uvec, t);
			if (f.x || f.y || f.z) {
				vm_vector_2_matrix(&o->orient, &f, &u, NULL);
			}
		}
	}
}

static void restore(void) {
	int i;
	for (i = 0; i < MAX_OBJECTS; i++) {
		if (Saved[i].moved) {
			Objects[i].pos = Saved[i].pos;
			Objects[i].orient = Saved[i].orient;
			Objects[i].segnum = Saved[i].segnum;
			Saved[i].moved = 0;
		}
	}
}

void gx_frame_render_begin(void) {
	fix now, dt;
	if (!Inited) {
		gx_frame_reset();
	}
	now = timer_get_fixed_seconds();
	dt = now - Frame_start;
	if (dt > 0 && dt < F1_0 / 5) {
		Frame_interval += (dt - Frame_interval) / 8;	// smoothed: vsync jitter mustn't show
	}
	Frame_start = now;
	if (dt < F1_0 / 1000) dt = F1_0 / 1000;
	if (dt > F1_0 / 5) dt = F1_0 / 5;

	Saved_frame_time = FrameTime;
	if (paced()) {
		FrameTime = dt;	// what the drawing times goes by the frames (by the steps otherwise)
	}
	FrameCount = Logic_frame_count;
	Render_frames++;
	{
		fix t = interpolation();
		if (t < F1_0) {
			apply(t);
		}
	}
}

void gx_frame_render_end(void) {
	restore();
	FrameCount = Logic_frame_count;	// (the drawing's own count of it isn't the steps')
	FrameTime = Saved_frame_time;
}

int gx_frame_render_parity(void) {
	return Render_frames & 1;
}

int gx_frame_logic_due(void) {
	if (!paced() || !Have_states) {
		return 1;
	}
	// Due when the next frame begins (a frame after the one just drawn began: that, not the
	// clock after the buffer swap, so how long drawing took doesn't matter) at the next step's
	// time, give or take half a frame
	return Frame_start + Frame_interval >= State_time + STEP - Frame_interval / 2;
}

void gx_frame_logic_begin(void) {
	int i;
	fix now = timer_get_fixed_seconds(), next = State_time + STEP;
	for (i = 0; i < MAX_OBJECTS; i++) {
		object *o = &Objects[i];
		if (i <= Highest_object_index && o->type != OBJ_NONE) {
			Prev_state[i].signature = o->signature;
			Prev_state[i].pos = o->pos;
			Prev_state[i].orient = o->orient;
			Prev_state[i].segnum = o->segnum;
		} else {
			Prev_state[i].signature = -1;
		}
	}
	Logic_frame_count++;
	FrameCount = Logic_frame_count;
	Prev_state_time = State_time;
	Paced_step = Have_states && paced() && now - next <= RESYNC && next - now <= RESYNC;
	State_time = Paced_step ? next : now;
	In_step = 1;
	Reset_in_step = 0;
}

fix gx_frame_step_time(fix measured) {
	return In_step && Paced_step && !Unpaced ? STEP : measured;
}

void gx_frame_logic_end(void) {
	In_step = 0;
	Logic_frame_count = FrameCount;
	Have_states = !Reset_in_step;
	Reset_in_step = 0;
}

void gx_frame_unpaced_begin(void) {
	Unpaced++;
}

void gx_frame_unpaced_end(void) {
	Unpaced--;
}
