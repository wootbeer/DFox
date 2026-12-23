/*
 * DFox: Descent on rails.
 *
 * Track: when a level starts, a route is found through the segment graph
 * (doors count as open, keys don't matter): from the player start past each
 * key's room in turn (blue, red, gold) to the reactor (or the boss), then on
 * to the exit. Every detour that comes back the way it went (a dead-end key
 * room, say) is cut out, so the ship never flies the same tunnel twice in a
 * leg. The route goes through the middle of each opening between segments;
 * that line is rounded off (Chaikin), checked to stay inside the mine, and
 * sampled every TRACK_STEP units. Each sample has a frame (forward, up,
 * right: up is carried along the track and pulled gently towards the
 * segments' own up, so the view never spins) and the free room around it
 * left, right, above and below, measured with rays.
 *
 * Flying: the ship moves along the track by itself. The player slides it
 * inside the tunnel's cross-section (the free room, less the ship's size)
 * and aims a crosshair that moves on its own (mouse / right stick). E / Q
 * (RB / LB) speed up and slow down; nothing turns the ship around.
 *
 * Set pieces: the ship stops in front of the reactor (or the boss) until it
 * is destroyed, then turns and heads for the exit at whatever speed the
 * countdown needs. Doors ahead open by themselves; blastable walls left
 * standing break as the ship reaches them; force fields on the track are
 * gone. Keys are removed from the level. Robots behind the ship stop
 * shooting and, once well behind, vanish. Matcens, lights and the exit work
 * through the level's own triggers as the ship flies through them.
 */
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include <string.h>

#include "inferno.h"
#include "game.h"
#include "object.h"
#include "player.h"
#include "controls.h"
#include "key.h"
#include "kconfig.h"
#include "args.h"
#include "gameseg.h"
#include "gameseq.h"
#include "endlevel.h"
#include "vecmat.h"
#include "fvi.h"
#include "wall.h"
#include "switch.h"
#include "fuelcen.h"
#include "gauges.h"
#include "weapon.h"
#include "laser.h"
#include "gamefont.h"
#include "gr.h"
#include "3d.h"
#include "robot.h"
#include "powerup.h"
#include "ai.h"
#include "physics.h"
#include "newdemo.h"
#include "rails.h"

int Rails_enabled = 1;
int Rails_draw_viewer = 0;
int Rails_invert_y = 0;
int Rails_aim_assist = 1;
int Rails_show_track = 0;

extern fix Cruise_speed;
extern int Player_num;
extern int Player_is_dead;
extern void platform_log(const char *fmt, ...);

// ---------------------------------------------------------------------------
// Track

#define TRACK_STEP	2.0f		// units between samples
#define MAX_TRACK	24000
#define MAX_PORTALS	1024
#define MAX_POLY	(MAX_SEGMENTS * 3)
#define EXT_MAX		60.0f		// free room measured up to this far
#define TURN_POINTS	40		// samples for the turn-around at the reactor

typedef struct { float x, y, z; } v3;

typedef struct {
	vms_vector pos, f, u, r;
	fix dist;			// along the track
	fix ext[4];			// free room: +r, -r, +u, -u
	short seg;
} rail_pt;

typedef struct {
	fix dist;
	short seg, side, wall;
	char done;
} rail_portal;

static rail_pt Track[MAX_TRACK];
static int Track_n;
static rail_portal Portals[MAX_PORTALS];
static int N_portals;
static int Hold_index = -1;		// stop here until the reactor / boss is destroyed
static int Target_obj = -1, Target_sig = -1, Target_type = 0;	// 1 reactor, 2 boss
static short Exit_seg = -1, Exit_side = -1;
static int Legs;
static short Seg_track[MAX_SEGMENTS];	// nearest track sample to each segment (-1 none)
static int Segs_on_track;
static int Need_build = 1;

// Flight state
static fix Rail_s;			// distance along the track
static int Rail_idx;			// sample at or before Rail_s
static fix Off_x, Off_y, Vel_x, Vel_y;	// offset from the track in its frame, and its speed
static fix Speed;
static fix Boost_gauge = F1_0;		// 0..1, drains while boosting or braking
static int Boost_spent;			// run dry: not again till half full
static int Was_dead;
static fix Death_s;
static int Exit_fired;
static int Hold_msg, Escape_msg;
static fix Saved_drag = -1;
static short Saved_flags;

// Crosshair, in game-screen pixels, and what it points at.
static int Ret_x = -1, Ret_y = -1;
static fix Ret_fx, Ret_fy;		// gamepad: fractional position
static fix Pad_idle;
static int Ship_sx = -1, Ship_sy = -1, Ahead_sx = -1, Ahead_sy = -1;
static vms_vector Aim_point;
static int Aim_valid;
static int Lock_obj = -1, Lock_sig = -1;
static vms_vector Cam_eye;
static void dump_track(void);
static fix Hold_blend;			// 0..1: the camera turning to the reactor / boss
#define GUIDE_DOTS 24
static short Guide_x[GUIDE_DOTS], Guide_y[GUIDE_DOTS];
static int N_guide;

// Robots behind the ship
static int Behind_sig[MAX_OBJECTS];
static char Behind[MAX_OBJECTS];

#define BASE_SPEED	i2f(39)
#define BOOST_SPEED	i2f(74)
#define BRAKE_SPEED	i2f(17)
#define BOOST_TIME	3		// seconds a full gauge lasts
#define BOOST_REFILL	4		// seconds to fill it
#define LAT_SPEED	i2f(62)
#define BOMB_LEAD	i2f(45)	// a bomb's speed over the ship's
#define SHIP_MARGIN	i2f(1)
#define CAM_BACK	i2f(24)
#define CAM_UP		i2f(7)
#define OPEN_AHEAD	i2f(110)
#define BLAST_AHEAD	i2f(14)
#define ENERGY_FLOOR	i2f(25)
#define ENERGY_REFILL	i2f(3)		// a second

static v3 v3_of(vms_vector *v) { v3 r = { f2fl(v->x), f2fl(v->y), f2fl(v->z) }; return r; }
static vms_vector vms_of(v3 a) { vms_vector r; r.x = fl2f(a.x); r.y = fl2f(a.y); r.z = fl2f(a.z); return r; }
static v3 add(v3 a, v3 b) { v3 r = { a.x + b.x, a.y + b.y, a.z + b.z }; return r; }
static v3 sub(v3 a, v3 b) { v3 r = { a.x - b.x, a.y - b.y, a.z - b.z }; return r; }
static v3 mul(v3 a, float k) { v3 r = { a.x * k, a.y * k, a.z * k }; return r; }
static float dot(v3 a, v3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static v3 cross(v3 a, v3 b) { v3 r = { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; return r; }
static float len(v3 a) { return sqrtf(dot(a, a)); }
static v3 norm(v3 a) { float l = len(a); return l > 1e-6f ? mul(a, 1.0f / l) : a; }

static v3 seg_center(int s)
{
	vms_vector c;
	compute_segment_center(&c, &Segments[s]);
	return v3_of(&c);
}

static v3 side_center(int s, int side)
{
	vms_vector c;
	compute_center_point_on_side(&c, &Segments[s], side);
	return v3_of(&c);
}

// A segment's own up: from its bottom side's middle to its top side's.
static void seg_up(segment *sp, vms_vector *up)
{
	vms_vector t, b;
	compute_center_point_on_side(&t, sp, WTOP);
	compute_center_point_on_side(&b, sp, WBOTTOM);
	vm_vec_sub(up, &t, &b);
	vm_vec_normalize(up);
}

// Can the route go through this side, and at what extra cost?
static int side_route(int s, int side, float *mult)
{
	segment *seg = &Segments[s];
	int w = seg->sides[side].wall_num;
	*mult = 1.0f;
	if (seg->children[side] < 0)
		return 0;
	if (w < 0)
		return 1;
	switch (Walls[w].type) {
	case WALL_OPEN:
	case WALL_ILLUSION:
		return 1;
	case WALL_DOOR:
		if (Walls[w].clip_num >= 0 && (WallAnims[Walls[w].clip_num].flags & WCF_HIDDEN))
			*mult = 3.0f;		// a secret door: only if there's no other way
		else
			*mult = 1.2f;
		return 1;
	case WALL_BLASTABLE:
		*mult = 1.5f;
		return 1;
	case WALL_CLOSED:			// force field
		*mult = 6.0f;
		return 1;
	}
	return 0;
}

// Shortest route from a to b; used segments cost more. Returns the length
// of the segment list written to out (0 if there is none).
static float Dist[MAX_SEGMENTS];
static short Prev[MAX_SEGMENTS];
static char Done[MAX_SEGMENTS];
static char Used[MAX_SEGMENTS];
static v3 Centers[MAX_SEGMENTS];

static int route(int a, int b, short *out, int max)
{
	int n = Highest_segment_index + 1, i, k, cnt;
	if (a < 0 || b < 0)
		return 0;
	for (i = 0; i < n; i++) {
		Dist[i] = 1e30f;
		Prev[i] = -1;
		Done[i] = 0;
	}
	Dist[a] = 0;
	for (;;) {
		int best = -1, side;
		float bd = 1e30f;
		for (i = 0; i < n; i++)
			if (!Done[i] && Dist[i] < bd) {
				bd = Dist[i];
				best = i;
			}
		if (best < 0 || best == b)
			break;
		Done[best] = 1;
		for (side = 0; side < MAX_SIDES_PER_SEGMENT; side++) {
			float mult, d;
			int ch = Segments[best].children[side];
			if (!side_route(best, side, &mult) || Done[ch])
				continue;
			d = len(sub(Centers[ch], Centers[best])) * mult * (Used[ch] ? 4.0f : 1.0f);
			if (bd + d < Dist[ch]) {
				Dist[ch] = bd + d;
				Prev[ch] = best;
			}
		}
	}
	if (Dist[b] >= 1e30f)
		return 0;
	cnt = 0;
	for (k = b; k >= 0; k = Prev[k])
		cnt++;
	if (cnt > max)
		return 0;
	i = cnt;
	for (k = b; k >= 0; k = Prev[k])
		out[--i] = k;
	return cnt;
}

static int connect_side(int a, int b)
{
	int side;
	for (side = 0; side < MAX_SIDES_PER_SEGMENT; side++)
		if (Segments[a].children[side] == b)
			return side;
	return -1;
}

static short Path[MAX_SEGMENTS * 4];
static v3 Poly[MAX_POLY], Poly2[MAX_POLY * 2];
static short Poly_seg[MAX_POLY];

// Leg as a polyline through the openings. first: start here instead of at the
// first segment's centre; last_side >= 0: end on that side of the last segment.
static int leg_poly(short *p, int n, v3 *first, int last_side, v3 *out, short *oseg)
{
	int i, m = 0;
	out[m] = first ? *first : seg_center(p[0]);
	oseg[m++] = p[0];
	for (i = 0; i + 1 < n && m < MAX_POLY - 2; i++) {
		int side = connect_side(p[i], p[i + 1]);
		if (side < 0)
			continue;
		out[m] = side_center(p[i], side);
		oseg[m++] = p[i];
	}
	out[m] = last_side >= 0 ? side_center(p[n - 1], last_side) : seg_center(p[n - 1]);
	oseg[m++] = p[n - 1];
	return m;
}

static int chaikin(v3 *in, int n, v3 *out)
{
	int i, m = 0;
	out[m++] = in[0];
	for (i = 0; i + 1 < n; i++) {
		v3 a = in[i], b = in[i + 1];
		out[m++] = add(mul(a, 0.75f), mul(b, 0.25f));
		out[m++] = add(mul(a, 0.25f), mul(b, 0.75f));
	}
	out[m++] = in[n - 1];
	return m;
}

static int inside(v3 p, int *seg)
{
	vms_vector v = vms_of(p);
	int s = find_point_seg(&v, *seg >= 0 ? *seg : -1);
	if (s < 0)
		return 0;
	*seg = s;
	return 1;
}

// Sample a polyline every TRACK_STEP into the track. Returns 0 (and adds
// nothing) if a sample falls outside the mine.
static int add_samples(v3 *pl, int n, int seg0, int commit)
{
	int i, seg = seg0, start = Track_n, cnt = 0;
	float carry = 0;
	for (i = 0; i + 1 < n; i++) {
		v3 a = pl[i], d = sub(pl[i + 1], pl[i]);
		float l = len(d), t;
		if (l < 1e-4f)
			continue;
		for (t = carry; t < l; t += TRACK_STEP) {
			v3 p = add(a, mul(d, t / l));
			if (!inside(p, &seg)) {
				Track_n = start;
				return 0;
			}
			if (commit) {
				if (Track_n >= MAX_TRACK)
					return 1;
				Track[Track_n].pos = vms_of(p);
				Track[Track_n].seg = seg;
				Track_n++;
			}
			cnt++;
		}
		carry = t - l;
	}
	if (commit && Track_n < MAX_TRACK) {
		v3 p = pl[n - 1];
		int s = seg;
		if (inside(p, &s)) {
			Track[Track_n].pos = vms_of(p);
			Track[Track_n].seg = s;
			Track_n++;
		}
	}
	return 1;
}

// Smooth a polyline as much as stays inside the mine, then sample it.
static void add_leg(v3 *pl, int n, int seg0)
{
	int it;
	for (it = 3; it >= 0; it--) {
		int m = n, k;
		static v3 a[MAX_POLY * 16], b[MAX_POLY * 16];
		memcpy(a, pl, n * sizeof(v3));
		for (k = 0; k < it && m * 2 + 2 < MAX_POLY * 16; k++) {
			m = chaikin(a, m, b);
			memcpy(a, b, m * sizeof(v3));
		}
		if (add_samples(a, m, seg0, 0) || it == 0) {
			add_samples(a, m, seg0, 1);
			return;
		}
	}
}

static fix free_room(rail_pt *t, vms_vector *dir)
{
	fvi_query fq;
	fvi_info hit;
	vms_vector p1;
	vm_vec_scale_add(&p1, &t->pos, dir, fl2f(EXT_MAX));
	fq.p0 = &t->pos;
	fq.startseg = t->seg;
	fq.p1 = &p1;
	fq.rad = 0;
	fq.thisobjnum = -1;
	fq.ignore_obj_list = NULL;
	fq.flags = 0;
	if (find_vector_intersection(&fq, &hit) == HIT_NONE)
		return fl2f(EXT_MAX);
	return vm_vec_dist(&hit.hit_pnt, &t->pos);
}

static void build_frames(void)
{
	int i, k;
	v3 up;
	static v3 F[MAX_TRACK], U[MAX_TRACK];
	vms_vector su;

	for (i = 0; i < Track_n; i++) {
		int a = i > 2 ? i - 2 : 0, b = i + 2 < Track_n ? i + 2 : Track_n - 1;
		v3 d = sub(v3_of(&Track[b].pos), v3_of(&Track[a].pos));
		if (len(d) < 1e-3f)
			d = i ? F[i - 1] : (v3){ 0, 0, 1 };
		F[i] = norm(d);
	}
	// Turn-around samples sit on one spot: give them directions swinging
	// from the way in to the way out.
	for (i = 0; i < Track_n; i++) {
		int j = i;
		while (j + 1 < Track_n && vm_vec_dist_quick(&Track[j + 1].pos, &Track[i].pos) < F1_0 / 64)
			j++;
		if (j - i >= 3) {
			v3 f0 = i > 0 ? F[i - 1] : F[i], f1 = j + 1 < Track_n ? F[j + 1] : F[j];
			float c = dot(f0, f1), ang;
			v3 w = sub(f1, mul(f0, c));
			if (len(w) < 1e-3f) {
				seg_up(&Segments[Track[i].seg], &su);
				w = cross(v3_of(&su), f0);
			}
			w = norm(w);
			ang = acosf(c > 1 ? 1 : c < -1 ? -1 : c);
			for (k = i; k <= j; k++) {
				float t = (float)(k - i) / (float)(j - i) * ang;
				F[k] = norm(add(mul(f0, cosf(t)), mul(w, sinf(t))));
			}
			i = j;
		}
	}
	up = (v3){ 0, 1, 0 };
	if (fabsf(F[0].y) > 0.85f) {
		seg_up(&Segments[Track[0].seg], &su);
		up = v3_of(&su);
	}
	for (i = 0; i < Track_n; i++) {
		v3 f = F[i], segup;
		up = sub(up, mul(f, dot(up, f)));
		if (len(up) < 1e-3f)
			up = norm(cross(f, (v3){ 1, 0, 0 }));
		up = norm(up);
		// Descent's mines are built floor by floor: keep the world's up
		// wherever the track isn't climbing steeply (shafts carry theirs)
		segup = (v3){ 0, 1, 0 };
		if (fabsf(f.y) < 0.85f) {
			float k = fabsf(f.y) < 0.6f ? 0.12f : 0.04f;
			segup = norm(sub(segup, mul(f, dot(segup, f))));
			up = norm(add(mul(up, 1.0f - k), mul(segup, k)));
		}
		U[i] = up;
	}
	// soften the up vector's wobble
	for (i = 0; i < Track_n; i++) {
		v3 s = { 0, 0, 0 }, f = F[i];
		for (k = i - 8; k <= i + 8; k++)
			if (k >= 0 && k < Track_n)
				s = add(s, U[k]);
		s = sub(s, mul(f, dot(s, f)));
		if (len(s) < 1e-3f)
			s = U[i];
		s = norm(s);
		Track[i].f = vms_of(f);
		Track[i].u = vms_of(s);
		Track[i].r = vms_of(cross(s, f));
	}
	for (i = 0; i < Track_n; i++) {
		vms_vector d[4];
		d[0] = Track[i].r;
		d[1] = Track[i].r; vm_vec_negate(&d[1]);
		d[2] = Track[i].u;
		d[3] = Track[i].u; vm_vec_negate(&d[3]);
		for (k = 0; k < 4; k++)
			Track[i].ext[k] = free_room(&Track[i], &d[k]);
	}
	// what's close ahead or behind limits the room here too, so walls don't
	// pop in
	{
		static fix e[MAX_TRACK][4];
		for (i = 0; i < Track_n; i++)
			for (k = 0; k < 4; k++) {
				int j;
				fix m = Track[i].ext[k];
				for (j = i - 5; j <= i + 5; j++)
					if (j >= 0 && j < Track_n && Track[j].ext[k] < m)
						m = Track[j].ext[k];
				e[i][k] = m;
			}
		for (i = 0; i < Track_n; i++)
			for (k = 0; k < 4; k++)
				Track[i].ext[k] = e[i][k];
		// and a narrowing ahead (a pillar, a ledge) eases the ship over
		// to the open side as it comes, not at the last moment
		for (i = 0; i < Track_n; i++)
			for (k = 0; k < 4; k++) {
				int j;
				fix m = Track[i].ext[k];
				for (j = i - 40; j <= i + 40; j++)
					if (j >= 0 && j < Track_n) {
						fix c = Track[j].ext[k] + (j > i ? j - i : i - j) * (F1_0 * 6 / 10);
						if (c < m)
							m = c;
					}
				e[i][k] = m;
			}
		for (i = 0; i < Track_n; i++)
			for (k = 0; k < 4; k++)
				Track[i].ext[k] = e[i][k];
	}
	Track[0].dist = 0;
	for (i = 1; i < Track_n; i++) {
		fix d = vm_vec_dist(&Track[i].pos, &Track[i - 1].pos);
		if (d < F1_0)
			d = fl2f(TRACK_STEP);	// (turning on the spot still takes time)
		Track[i].dist = Track[i - 1].dist + d;
	}
}

static void find_portals(void)
{
	int i;
	N_portals = 0;
	for (i = 1; i < Track_n && N_portals < MAX_PORTALS; i++) {
		int a = Track[i - 1].seg, b = Track[i].seg, side, w;
		if (a == b)
			continue;
		side = connect_side(a, b);
		if (side < 0)
			continue;
		w = Segments[a].sides[side].wall_num;
		if (w < 0)
			continue;
		Portals[N_portals].dist = Track[i].dist;
		Portals[N_portals].seg = a;
		Portals[N_portals].side = side;
		Portals[N_portals].wall = w;
		Portals[N_portals].done = 0;
		N_portals++;
		// a force field on the track is gone
		if (Walls[w].type == WALL_CLOSED) {
			int cs = find_connect_side(&Segments[a], &Segments[b]);
			Walls[w].type = WALL_OPEN;
			if (cs >= 0 && Segments[b].sides[cs].wall_num >= 0)
				Walls[Segments[b].sides[cs].wall_num].type = WALL_OPEN;
		}
	}
}

// Nearest track sample for every segment (by hops through open sides).
static void map_segments(void)
{
	static short queue[MAX_SEGMENTS];
	int head = 0, tail = 0, i;
	for (i = 0; i <= Highest_segment_index; i++)
		Seg_track[i] = -1;
	Segs_on_track = 0;
	for (i = 0; i < Track_n; i++)
		if (Seg_track[Track[i].seg] < 0) {
			Seg_track[Track[i].seg] = i;
			queue[tail++] = Track[i].seg;
			Segs_on_track++;
		}
	while (head < tail) {
		int s = queue[head++], side;
		for (side = 0; side < MAX_SIDES_PER_SEGMENT; side++) {
			int ch = Segments[s].children[side];
			if (ch >= 0 && Seg_track[ch] < 0) {
				Seg_track[ch] = Seg_track[s];
				queue[tail++] = ch;
			}
		}
	}
}

// Keys are gone: doors need none, and no key lies anywhere or drops.
static void remove_keys(void)
{
	int i;
	for (i = 0; i < Num_walls; i++) {
		int j, reactor_lock = 0;
		for (j = 0; j < ControlCenterTriggers.num_links; j++)
			if (Segments[ControlCenterTriggers.seg[j]].sides[ControlCenterTriggers.side[j]].wall_num == i)
				reactor_lock = 1;
		if (Walls[i].type == WALL_DOOR) {
			Walls[i].keys = KEY_NONE;
			if (!reactor_lock)
				Walls[i].flags &= ~WALL_DOOR_LOCKED;
		}
	}
	for (i = 0; i <= Highest_object_index; i++) {
		object *o = &Objects[i];
		if (o->type == OBJ_POWERUP && (o->id == POW_KEY_BLUE || o->id == POW_KEY_RED || o->id == POW_KEY_GOLD))
			o->flags |= OF_SHOULD_BE_DEAD;
		if (o->type == OBJ_ROBOT && o->contains_type == OBJ_POWERUP &&
			(o->contains_id == POW_KEY_BLUE || o->contains_id == POW_KEY_RED || o->contains_id == POW_KEY_GOLD))
			o->contains_count = 0;
	}
}

static int key_seg(int id)
{
	int i;
	for (i = 0; i <= Highest_object_index; i++) {
		object *o = &Objects[i];
		if (o->type == OBJ_POWERUP && o->id == id)
			return o->segnum;
		if (o->type == OBJ_ROBOT && o->contains_type == OBJ_POWERUP && o->contains_id == id && o->contains_count > 0)
			return o->segnum;
	}
	return -1;
}

#define MAX_WAY 40
static int Turns;

static void add_turn(void)
{
	int k;
	for (k = 0; k < TURN_POINTS && Track_n > 0 && Track_n < MAX_TRACK; k++, Track_n++)
		Track[Track_n] = Track[Track_n - 1];
}

// One stretch of the route, without turning back, into the track. last_side:
// end on that side of the last segment (the exit). at_target: stop short of
// the reactor / boss, facing it.
static void add_piece(short *p, int n, int last_side, int at_target)
{
	int m = leg_poly(p, n, NULL, last_side, Poly, Poly_seg);
	(void)at_target;	// trimmed later, by hold_point()
	if (m < 2) {
		Poly[1] = Poly[0];
		m = 2;
	}
	add_leg(Poly, m, p[0]);
}

static int sees(vms_vector *from, int seg, vms_vector *to, fix rad)
{
	fvi_query fq;
	fvi_info hit;
	fq.p0 = from;
	fq.startseg = seg;
	fq.p1 = to;
	fq.rad = rad;
	fq.thisobjnum = -1;
	fq.ignore_obj_list = NULL;
	fq.flags = 0;
	return find_vector_intersection(&fq, &hit) == HIT_NONE;
}

// The last sample of leg 1 that sees the target with room rad around the
// line of sight, ideally from a good distance.
static int hold_search(fix rad)
{
	vms_vector *tp = &Objects[Target_obj].pos;
	fix size = Objects[Target_obj].size;
	fix keep = fixmul(size, fl2f(2.5f)) + i2f(18);
	fix min_d = fixmul(size, fl2f(1.5f)) + i2f(10);
	int i, close_i = -1, first = -1;
	for (i = Track_n - 1; i > 0; i--) {
		fix d = vm_vec_dist(&Track[i].pos, tp);
		if (d < min_d)
			continue;
		if (first < 0)
			first = i;
		// both: a wide ray can slip past a wall that a thin one hits
		if (sees(&Track[i].pos, Track[i].seg, tp, 0) && (!rad || sees(&Track[i].pos, Track[i].seg, tp, rad))) {
			if (d >= keep)
				return i;
			if (close_i < 0)
				close_i = i;
		}
		if ((first - i) * 2 > f2i(keep) + 120)	// samples are 2 units apart
			break;
	}
	return close_i;
}

// Where leg 1 stops: the last sample that can see the target from a good
// distance (closer in round a corner), with room for the ship's shots to
// get past ledges; then a thin line of sight; then the distance alone.
static void hold_point(void)
{
	vms_vector *tp = &Objects[Target_obj].pos;
	fix keep = fixmul(Objects[Target_obj].size, fl2f(2.5f)) + i2f(18);
	int i = hold_search(ConsoleObject->size);
	if (i <= 0)
		i = hold_search(0);
	if (i <= 0) {
		platform_log("rails: no clear view of the target");
		for (i = Track_n - 1; i > 1 && vm_vec_dist(&Track[i].pos, tp) < keep; i--)
			;
	}
	Track_n = i + 1;
}

// The boss teleports about its part of the level; on rails it may only
// land where the ship, holding in front of it, can see and shoot it.
static void boss_arena(void)
{
	extern int Num_boss_teleport_segs;
	extern short Boss_teleport_segs[];
	rail_pt *h = &Track[Track_n - 1];
	vms_vector fwd, c;
	int i, n = 0;
	vm_vec_sub(&fwd, &h->pos, &Track[Track_n > 6 ? Track_n - 6 : 0].pos);
	vm_vec_normalize_quick(&fwd);
	for (i = 0; i < Num_boss_teleport_segs; i++) {
		int s = Boss_teleport_segs[i];
		vms_vector d;
		compute_segment_center(&c, &Segments[s]);
		vm_vec_sub(&d, &c, &h->pos);
		if (vm_vec_mag(&d) > i2f(260) || vm_vec_mag(&d) < i2f(30) || vm_vec_dot(&d, &fwd) <= 0)
			continue;
		if (!sees(&h->pos, h->seg, &c, 0) || !sees(&h->pos, h->seg, &c, ConsoleObject->size))
			continue;
		Boss_teleport_segs[n++] = s;
	}
	platform_log("rails: boss may teleport to %d of %d segments", n, Num_boss_teleport_segs);
	if (n > 0)
		Num_boss_teleport_segs = n;
}

// In a tunnel level (tunnel.c) the track is the tunnel's middle, straight
// through to the exit door; the ship holds in front of the reactor / boss.
static void rails_build_tunnel(void)
{
	static vms_vector tp[MAX_SEGMENTS + 2];
	static short ts[MAX_SEGMENTS + 2];
	int i, n = tunnel_path(tp, ts, MAX_SEGMENTS + 2), full;
	for (i = 0; i < n && i < MAX_POLY; i++)
		Poly[i] = v3_of(&tp[i]);
	if (n < 2 || !add_samples(Poly, n, ts[0], 1)) {
		platform_log("rails: tunnel track failed (%d points)", n);
		Track_n = 0;
		return;
	}
	Legs = 1;
	Turns = 0;
	full = Track_n;
	if (Target_obj >= 0) {
		int best = Track_n - 1;
		fix bd = F1_0 * 30000;
		for (i = 0; i < Track_n; i++) {
			fix d = vm_vec_dist_quick(&Track[i].pos, &Objects[Target_obj].pos);
			if (d < bd) {
				bd = d;
				best = i;
			}
		}
		Track_n = best + 1;
		hold_point();
		if (Target_type == 2)
			boss_arena();
		Hold_index = Track_n - 1;
		Track_n = full;
	}
	build_frames();
	find_portals();
	map_segments();
	dump_track();
	platform_log("rails: level %d (tunnel): %d samples, %.0f units, hold %d, target %s, exit %s",
		Current_level_num, Track_n, f2fl(Track[Track_n - 1].dist), Hold_index,
		Target_type == 1 ? "reactor" : Target_type == 2 ? "boss" : "none", Exit_seg >= 0 ? "yes" : "no");
}

static void rails_build(void)
{
	int i, n, start, target_seg = -1;
	int way[MAX_WAY], n_way = 0;
	v3 hold_pos;
	int hold_seg;

	Track_n = 0;
	N_portals = 0;
	Hold_index = -1;
	Target_obj = -1;
	Target_type = 0;
	Exit_seg = Exit_side = -1;
	Legs = 0;
	Turns = 0;
	memset(Used, 0, sizeof(Used));
	memset(Behind, 0, sizeof(Behind));
	for (i = 0; i <= Highest_segment_index; i++)
		Centers[i] = seg_center(i);

	start = ConsoleObject->segnum;
	way[n_way++] = start;
	{
		int keys[3] = { POW_KEY_BLUE, POW_KEY_RED, POW_KEY_GOLD };
		for (i = 0; i < 3; i++) {
			int s = key_seg(keys[i]);
			if (s >= 0)
				way[n_way++] = s;
		}
	}
	for (i = 0; i <= Highest_object_index; i++) {
		object *o = &Objects[i];
		if (o->type == OBJ_CNTRLCEN) {
			Target_obj = i;
			Target_type = 1;
			break;
		}
	}
	if (Target_obj < 0)
		for (i = 0; i <= Highest_object_index; i++) {
			object *o = &Objects[i];
			if (o->type == OBJ_ROBOT && Robot_info[o->id].boss_flag) {
				Target_obj = i;
				Target_type = 2;
				break;
			}
		}
	for (i = 0; i < Num_walls; i++)
		if (Walls[i].trigger >= 0 && (Triggers[Walls[i].trigger].flags & TRIGGER_EXIT)) {
			Exit_seg = Walls[i].segnum;
			Exit_side = Walls[i].sidenum;
			break;
		}
	if (Target_obj >= 0) {
		Target_sig = Objects[Target_obj].signature;
		target_seg = Objects[Target_obj].segnum;
		way[n_way++] = target_seg;
	} else if (Exit_seg >= 0)
		way[n_way++] = Exit_seg;
	remove_keys();

	if (tunnel_active()) {
		rails_build_tunnel();
		return;
	}

	// Hostages: each visited where it adds the least flying (before the target).
	for (i = 0; i <= Highest_object_index && n_way < MAX_WAY; i++) {
		object *o = &Objects[i];
		int j, best_j = -1, last = Target_obj >= 0 ? n_way - 1 : n_way;
		float best = 1e30f;
		if (o->type != OBJ_HOSTAGE)
			continue;
		for (j = 1; j <= last; j++) {
			v3 c = Centers[o->segnum], pa = Centers[way[j - 1]];
			float add_len = len(sub(c, pa));
			if (j < n_way)
				add_len += len(sub(Centers[way[j]], c)) - len(sub(Centers[way[j]], pa));
			if (add_len < best) {
				best = add_len;
				best_j = j;
			}
		}
		if (best_j < 0)
			continue;
		memmove(&way[best_j + 1], &way[best_j], (n_way - best_j) * sizeof(way[0]));
		way[best_j] = o->segnum;
		n_way++;
	}

	// Leg 1: start, keys and hostages, target. The way back out of a dead
	// end (a key room) is flown too, after turning round in it.
	n = 0;
	Path[n++] = start;
	Used[start] = 1;
	for (i = 1; i < n_way; i++) {
		static short tmp[MAX_SEGMENTS];
		int k, m;
		if (way[i] == Path[n - 1])
			continue;
		m = route(Path[n - 1], way[i], tmp, MAX_SEGMENTS);
		if (m == 0)
			platform_log("rails: no route from segment %d to %d (waypoint %d of %d)", Path[n - 1], way[i], i, n_way - 1);
		for (k = 1; k < m && n < MAX_SEGMENTS * 4; k++) {
			Path[n++] = tmp[k];
			Used[tmp[k]] = 1;
		}
	}
	{
		int a0 = 0, k;
		int end_side = (Target_obj < 0 && Exit_seg >= 0 && Path[n - 1] == Exit_seg) ? Exit_side : -1;
		for (k = 1; k < n; k++) {
			int reverse = k + 1 < n && Path[k - 1] == Path[k + 1];
			if (!reverse && k != n - 1)
				continue;
			add_piece(&Path[a0], k - a0 + 1, k == n - 1 ? end_side : -1, k == n - 1);
			if (reverse) {
				add_turn();
				Turns++;
			}
			a0 = k;
		}
		if (n == 1)
			add_piece(Path, 1, end_side, 1);
		Legs = 1;
	}
	if (Track_n < 2) {
		platform_log("rails: no track (start seg %d)", start);
		Track_n = 0;
		return;
	}
	if (Target_obj >= 0)
		hold_point();
	if (Target_type == 2)
		boss_arena();
	hold_pos = v3_of(&Track[Track_n - 1].pos);
	hold_seg = Track[Track_n - 1].seg;
	if (Target_obj >= 0)
		Hold_index = Track_n - 1;

	// Leg 2: on to the exit.
	if (Exit_seg >= 0 && Target_obj >= 0) {
		n = route(hold_seg, Exit_seg, Path, MAX_SEGMENTS);
		if (n > 0) {
			int m = leg_poly(Path, n, &hold_pos, Exit_side, Poly, Poly_seg);
			add_turn();		// turn on the spot
			add_leg(Poly, m, hold_seg);
			Legs = 2;
		}
	}
	build_frames();
	find_portals();
	map_segments();
	dump_track();
	platform_log("rails: level %d: %d samples, %.0f units, %d legs, %d turns, target %s, exit %s, %d of %d segments on track",
		Current_level_num, Track_n, f2fl(Track[Track_n - 1].dist), Legs, Turns,
		Target_type == 1 ? "reactor" : Target_type == 2 ? "boss" : "none",
		Exit_seg >= 0 ? "yes" : "no", Segs_on_track, Highest_segment_index + 1);
}

// Testing: DFOX_TRACK_DUMP=<folder> writes trackNN.json there (the level's
// segment edges and the track), for maps of the route.
static void dump_track(void)
{
	const char *dir = getenv("DFOX_TRACK_DUMP");
	char path[1024];
	FILE *f;
	int i, k;
	static const int edges[12][2] = { {0,1},{1,2},{2,3},{3,0},{4,5},{5,6},{6,7},{7,4},{0,4},{1,5},{2,6},{3,7} };
	if (!dir)
		return;
	snprintf(path, sizeof(path), "%s/track%02d.json", dir, Current_level_num < 0 ? 100 - Current_level_num : Current_level_num);
	f = fopen(path, "w");
	if (!f)
		return;
	fprintf(f, "{\"level\":%d,\"hold\":%d,\"target\":%d,\"verts\":[", Current_level_num, Hold_index, Target_type);
	for (i = 0; i <= Highest_vertex_index; i++)
		fprintf(f, "%s[%.1f,%.1f,%.1f]", i ? "," : "", f2fl(Vertices[i].x), f2fl(Vertices[i].y), f2fl(Vertices[i].z));
	fprintf(f, "],\"edges\":[");
	{
		int first = 1;
		for (i = 0; i <= Highest_segment_index; i++)
			for (k = 0; k < 12; k++) {
				fprintf(f, "%s[%d,%d]", first ? "" : ",", Segments[i].verts[edges[k][0]], Segments[i].verts[edges[k][1]]);
				first = 0;
			}
	}
	fprintf(f, "],\"track\":[");
	for (i = 0; i < Track_n; i += 2)
		fprintf(f, "%s[%.1f,%.1f,%.1f]", i ? "," : "", f2fl(Track[i].pos.x), f2fl(Track[i].pos.y), f2fl(Track[i].pos.z));
	fprintf(f, "],\"objects\":[");
	{
		int first = 1;
		for (i = 0; i <= Highest_object_index; i++) {
			object *o = &Objects[i];
			if (o->type != OBJ_ROBOT && o->type != OBJ_HOSTAGE && o->type != OBJ_CNTRLCEN && o->type != OBJ_POWERUP)
				continue;
			fprintf(f, "%s[%d,%d,%.1f,%.1f,%.1f]", first ? "" : ",", o->type, o->id, f2fl(o->pos.x), f2fl(o->pos.y), f2fl(o->pos.z));
			first = 0;
		}
	}
	fprintf(f, "]}\n");
	fclose(f);
}

void rails_get_info(rails_info *info)
{
	memset(info, 0, sizeof(*info));
	info->points = Track_n;
	info->legs = Legs;
	info->hold_index = Hold_index;
	info->exit_found = Exit_seg >= 0;
	info->target_type = Target_type;
	info->length = Track_n ? Track[Track_n - 1].dist : 0;
	info->leg1_length = Hold_index >= 0 ? Track[Hold_index].dist : info->length;
	info->segs_on_track = Segs_on_track;
	info->segs_total = Highest_segment_index + 1;
}

void rails_level_loaded(void)
{
	Need_build = 1;
	Track_n = 0;
}

// ---------------------------------------------------------------------------
// Flight

static int rails_active_sub(void);
int rails_active(void)
{
	static int was = -1;
	int a = rails_active_sub();
	if (a != was && getenv("DFOX_RAILS_LOG")) {
		platform_log("rails: active %d (viewer %d console %d fmode %d endlevel %d dead %d)", a,
			Viewer ? (int)(Viewer - Objects) : -1, ConsoleObject ? (int)(ConsoleObject - Objects) : -1,
			Function_mode, Endlevel_sequence, Player_is_dead);
		was = a;
	}
	return a;
}

static int rails_active_sub(void)
{
	static int checked_args = 0;
	if (!checked_args) {
		checked_args = 1;
		if (FindArg("-firstperson"))
			Rails_enabled = 0;
	}
	return Rails_enabled && ConsoleObject && !(Game_mode & GM_MULTI) &&
		Newdemo_state != ND_STATE_PLAYBACK &&
		(Viewer == ConsoleObject || (Dead_player_camera && Viewer == Dead_player_camera)) &&
		Function_mode == FMODE_GAME && !Endlevel_sequence;
}

static int target_alive(void)
{
	object *o;
	if (Target_obj < 0)
		return 0;
	if (Fuelcen_control_center_destroyed)
		return 0;
	o = &Objects[Target_obj];
	return o->signature == Target_sig && o->type != OBJ_NONE && !(o->flags & (OF_SHOULD_BE_DEAD | OF_EXPLODING));
}

static fix end_dist(void)
{
	if (Hold_index >= 0 && target_alive())
		return Track[Hold_index].dist;
	return Track[Track_n - 1].dist;
}

static void set_idx(void)
{
	while (Rail_idx + 1 < Track_n && Track[Rail_idx + 1].dist <= Rail_s)
		Rail_idx++;
	while (Rail_idx > 0 && Track[Rail_idx].dist > Rail_s)
		Rail_idx--;
}

// The track's frame at Rail_s.
static void frame_at(fix s, vms_vector *pos, vms_matrix *m, int *seg)
{
	int i = 0;
	fix t, span;
	vms_vector f, u;
	if (s <= 0) i = 0;
	else {
		i = Rail_idx;
		while (i + 1 < Track_n && Track[i + 1].dist <= s) i++;
		while (i > 0 && Track[i].dist > s) i--;
	}
	if (i + 1 >= Track_n) {
		*pos = Track[Track_n - 1].pos;
		f = Track[Track_n - 1].f;
		u = Track[Track_n - 1].u;
		*seg = Track[Track_n - 1].seg;
	} else {
		span = Track[i + 1].dist - Track[i].dist;
		t = span > 0 ? fixdiv(s - Track[i].dist, span) : 0;
		if (t < 0) t = 0;
		if (t > F1_0) t = F1_0;
		pos->x = Track[i].pos.x + fixmul(Track[i + 1].pos.x - Track[i].pos.x, t);
		pos->y = Track[i].pos.y + fixmul(Track[i + 1].pos.y - Track[i].pos.y, t);
		pos->z = Track[i].pos.z + fixmul(Track[i + 1].pos.z - Track[i].pos.z, t);
		f.x = Track[i].f.x + fixmul(Track[i + 1].f.x - Track[i].f.x, t);
		f.y = Track[i].f.y + fixmul(Track[i + 1].f.y - Track[i].f.y, t);
		f.z = Track[i].f.z + fixmul(Track[i + 1].f.z - Track[i].f.z, t);
		u.x = Track[i].u.x + fixmul(Track[i + 1].u.x - Track[i].u.x, t);
		u.y = Track[i].u.y + fixmul(Track[i + 1].u.y - Track[i].u.y, t);
		u.z = Track[i].u.z + fixmul(Track[i + 1].u.z - Track[i].u.z, t);
		*seg = Track[i].seg;
	}
	vm_vector_2_matrix(m, &f, &u, NULL);
}

// ---- the track, for setpiece.c ----
fix rails_s(void) { return Rail_s; }
fix rails_speed(void) { return Speed; }
fix rails_length(void) { return Track_n ? Track[Track_n - 1].dist : 0; }
int rails_target(void) { return Target_obj; }

// The frame at s along the track, the segment there and the free room
// around it (+r, -r, +u, -u).
void rails_frame(fix s, vms_vector *pos, vms_matrix *m, int *seg, fix *ext)
{
	int i = Rail_idx, k;
	if (s < 0) s = 0;
	if (Track_n && s > Track[Track_n - 1].dist) s = Track[Track_n - 1].dist;
	frame_at(s, pos, m, seg);
	if (!ext)
		return;
	while (i + 1 < Track_n && Track[i + 1].dist <= s) i++;
	while (i > 0 && Track[i].dist > s) i--;
	for (k = 0; k < 4; k++)
		ext[k] = Track_n ? Track[i].ext[k] : 0;
}

// Where a point is in the track's terms: along it, and across (right, up).
int rails_locate(vms_vector *p, int seg, fix *s, fix *x, fix *y)
{
	int i = seg >= 0 && seg <= Highest_segment_index ? Seg_track[seg] : -1, tseg;
	vms_vector d, pos;
	vms_matrix m;
	if (!Track_n)
		return 0;
	if (i < 0) {
		fix best = 0x7fffffff;
		int j;
		for (j = 0; j < Track_n; j++) {
			fix dd = vm_vec_dist_quick(p, &Track[j].pos);
			if (dd < best) { best = dd; i = j; }
		}
	}
	for (;;) {
		if (i + 1 < Track_n) {
			vm_vec_sub(&d, p, &Track[i + 1].pos);
			if (vm_vec_dot(&d, &Track[i + 1].f) > 0) { i++; continue; }
		}
		if (i > 0) {
			vm_vec_sub(&d, p, &Track[i].pos);
			if (vm_vec_dot(&d, &Track[i].f) < 0) { i--; continue; }
		}
		break;
	}
	vm_vec_sub(&d, p, &Track[i].pos);
	*s = Track[i].dist + vm_vec_dot(&d, &Track[i].f);
	frame_at(*s, &pos, &m, &tseg);
	vm_vec_sub(&d, p, &pos);
	*x = vm_vec_dot(&d, &m.rvec);
	*y = vm_vec_dot(&d, &m.uvec);
	return 1;
}

void rails_filter_controls(void)
{
	int step;
	if (!rails_active() || (!Track_n && !Need_build))
		return;
	Controls.pitch_time = 0;
	Controls.heading_time = 0;
	Controls.bank_time = 0;
	Controls.sideways_thrust_time = 0;
	Controls.vertical_thrust_time = 0;
	Controls.forward_thrust_time = 0;
	Controls.rear_view_down_count = 0;
	Controls.rear_view_down_state = 0;
	Cruise_speed = 0;
	{	// testing: DFOX_AUTOFIRE=1 holds the trigger, DFOX_SLIDE=1 weaves about
		static int autofire = -1, slide = -1, pedal = -1;	// DFOX_PEDAL=1 boosts and brakes in turn
		if (autofire < 0) {
			pedal = getenv("DFOX_PEDAL") ? 1 : 0;
			autofire = getenv("DFOX_AUTOFIRE") ? 1 : 0;
			slide = getenv("DFOX_SLIDE") ? 1 : 0;
		}
		if (autofire) {
			// fusion fires on release and its charge flash hides the view: the
			// bot takes the best other gun instead
			if (Primary_weapon == FUSION_INDEX) {
				int k;
				for (k = FUSION_INDEX - 1; k > 0; k--)
					if (player_has_weapon(k, 0) & HAS_WEAPON_FLAG)
						break;
				select_weapon(k, 0, 0, 0);
			}
			Controls.fire_primary_state = 1;
			if (getenv("DFOX_GOD"))
				Players[Player_num].shields = i2f(200);
		}
		if (pedal) {
			int ph = f2i(GameTime) % 12;
			keyd_pressed[KEY_E] = ph >= 2 && ph < 6;
			keyd_pressed[KEY_Q] = ph >= 8 && ph < 10;
		}
		if (slide) {
			int ph = (GameTime >> 15) % 8;
			keyd_pressed[KEY_D] = ph < 2;
			keyd_pressed[KEY_A] = ph >= 4 && ph < 6;
			keyd_pressed[KEY_W] = ph == 1 || ph == 2 || ph == 3;
			keyd_pressed[KEY_S] = ph == 5 || ph == 6 || ph == 7;
		}
	}
	while ((step = platform_take_weapon_cycle(0)) != 0)
		do_weapon_select_step(0, step);
	while ((step = platform_take_weapon_cycle(1)) != 0)
		do_weapon_select_step(1, step);
	platform_take_wheel();
}

static fix approach(fix v, fix target, fix rate)
{
	fix d = target - v, k = fixmul(rate, FrameTime);
	if (k > F1_0) k = F1_0;
	return v + fixmul(d, k);
}

static void doors_and_walls(void)
{
	int i;
	for (i = 0; i < N_portals; i++) {
		rail_portal *pt = &Portals[i];
		segment *seg = &Segments[pt->seg];
		wall *w = &Walls[pt->wall];
		fix ahead = pt->dist - Rail_s;
		if (ahead < -i2f(4) || ahead > OPEN_AHEAD)
			continue;
		if (w->type == WALL_DOOR && !(WALL_IS_DOORWAY(seg, pt->side) & WID_FLY_FLAG)) {
			// the reactor's own locks stay until it is gone
			if ((w->flags & WALL_DOOR_LOCKED) && target_alive() && Hold_index >= 0 && pt->dist > Track[Hold_index].dist)
				continue;
			w->flags &= ~WALL_DOOR_LOCKED;
			if (w->linked_wall >= 0)
				Walls[w->linked_wall].flags &= ~WALL_DOOR_LOCKED;
			{
				int cs = find_connect_side(&Segments[seg->children[pt->side]], seg);
				if (cs >= 0 && Segments[seg->children[pt->side]].sides[cs].wall_num >= 0)
					Walls[Segments[seg->children[pt->side]].sides[cs].wall_num].flags &= ~WALL_DOOR_LOCKED;
			}
			if (w->state != WALL_DOOR_OPENING && w->state != WALL_DOOR_WAITING)
				wall_open_door(seg, pt->side);
		} else if (w->type == WALL_BLASTABLE && !(w->flags & WALL_BLASTED) && ahead < BLAST_AHEAD) {
			wall_destroy(seg, pt->side);
		}
	}
}

// The track sample nearest a point, near where the ship is on the track
// (the track can pass the same place twice).
// Robots level with the ship or behind it hold their fire (the player can't
// dodge what they can't see coming); once fully behind it and out of the
// camera's sight they are gone, with no explosion and no score.
static int seen_by_camera(object *o, vms_vector *fwd)
{
	vms_vector e, perp;
	fix ce;
	fvi_query fq;
	fvi_info hit;
	int eseg;
	vm_vec_sub(&e, &o->pos, &Cam_eye);
	ce = vm_vec_dot(&e, fwd);
	if (ce < o->size)
		return 0;
	vm_vec_scale_add(&perp, &e, fwd, -ce);
	if (vm_vec_mag_quick(&perp) - o->size > fixmul(ce, F1_0 * 11 / 10))
		return 0;		// outside the view (about 48 degrees off the middle)
	eseg = find_point_seg(&Cam_eye, ConsoleObject->segnum);
	if (eseg < 0)
		return 1;
	fq.p0 = &Cam_eye;
	fq.startseg = eseg;
	fq.p1 = &o->pos;
	fq.rad = 0;
	fq.thisobjnum = -1;
	fq.ignore_obj_list = NULL;
	fq.flags = FQ_TRANSWALL;
	return find_vector_intersection(&fq, &hit) == HIT_NONE;
}

static void robots_behind(object *ship, vms_vector *fwd)
{
	int i;
	for (i = 0; i <= Highest_object_index; i++) {
		object *o = &Objects[i];
		vms_vector d;
		fix ahead, dist;
		if (o->type != OBJ_ROBOT || i == Target_obj || Robot_info[o->id].boss_flag) {
			Behind[i] = 0;
			continue;
		}
		// a robot already blowing up finishes doing so (its explosion
		// still needs it)
		if (o->control_type == CT_EXPLOSION || (o->flags & (OF_EXPLODING | OF_SHOULD_BE_DEAD)))
			continue;
		if (Behind_sig[i] != o->signature) {
			Behind_sig[i] = o->signature;
			Behind[i] = 0;
		}
		vm_vec_sub(&d, &o->pos, &ship->pos);
		ahead = vm_vec_dot(&d, fwd);
		dist = vm_vec_mag_quick(&d);
		// may fire only from well ahead, inside a cone in front of the ship
		// and not from inside the fog
		Behind[i] = !(ahead > i2f(20) && ahead > dist / 2 && ahead < i2f(RAILS_FOG_END - 60));
		if (Behind[i])
			Ai_local_info[i].next_fire = F1_0;
		if (ahead < -(o->size + ship->size) && !setpiece_scripted(i) && !seen_by_camera(o, fwd))
			o->flags |= OF_SHOULD_BE_DEAD;
	}
}

int rails_robot_may_fire(object *robot)
{
	int i = robot - Objects;
	if (!rails_active() || i < 0 || i >= MAX_OBJECTS)
		return 1;
	return !Behind[i];
}

// Pickups near the ship ahead drift into it: the player can't turn to get them.
static void magnet(object *ship, vms_vector *fwd)
{
	int i;
	for (i = 0; i <= Highest_object_index; i++) {
		object *o = &Objects[i];
		vms_vector d;
		fix dist, ahead, step;
		int s;
		if (o->type != OBJ_POWERUP && o->type != OBJ_HOSTAGE)
			continue;
		vm_vec_sub(&d, &ship->pos, &o->pos);
		dist = vm_vec_mag_quick(&d);
		ahead = -vm_vec_dot(&d, fwd);
		if (dist > i2f(34) || dist < F1_0 || ahead < -i2f(4))
			continue;
		step = fixmul(i2f(90), FrameTime);
		if (step > dist)
			step = dist;
		vm_vec_scale(&d, fixdiv(step, dist));
		vm_vec_add2(&o->pos, &d);
		s = find_point_seg(&o->pos, o->segnum);
		if (s < 0) {
			vm_vec_sub2(&o->pos, &d);
			continue;
		}
		if (s != o->segnum)
			obj_relink(i, s);
	}
}

static void restore_physics(object *obj)
{
	if (Saved_drag >= 0) {
		obj->mtype.phys_info.drag = Saved_drag;
		obj->mtype.phys_info.flags = Saved_flags;
		Saved_drag = -1;
	}
}

int rails_flying_controls(object *obj)
{
	vms_vector tpos, want, d, fwd;
	vms_matrix m;
	int tseg;
	fix in_x = 0, in_y = 0, boost, target_speed, lim;
	float sx, sy;

	if (Need_build) {
		Need_build = 0;
		rails_build();
		Rail_s = 0;
		Rail_idx = 0;
		if (Track_n && obj->segnum >= 0 && Seg_track[obj->segnum] > 0) {	// (a restored game)
			Rail_idx = Seg_track[obj->segnum];
			Rail_s = Track[Rail_idx].dist;
		}
		Off_x = Off_y = Vel_x = Vel_y = 0;
		Speed = BASE_SPEED;
		Boost_gauge = F1_0;
		Boost_spent = 0;
		Exit_fired = 0;
		Hold_msg = Escape_msg = 0;
		Hold_blend = 0;
		Was_dead = 0;
		Ret_x = Ret_y = -1;
		setpiece_init();
	}
	if (!Track_n) {
		restore_physics(obj);
		return 0;	// no track: the original controls
	}
	if (Saved_drag < 0) {
		Saved_drag = obj->mtype.phys_info.drag;
		Saved_flags = obj->mtype.phys_info.flags;
	}
	obj->mtype.phys_info.drag = 0;
	obj->mtype.phys_info.flags &= ~(PF_LEVELLING | PF_WIGGLE | PF_TURNROLL);

	// back from a death: a little way back along the track
	if (Was_dead) {
		Was_dead = 0;
		Rail_s = Death_s - i2f(120);
		if (Rail_s < 0) Rail_s = 0;
		Rail_idx = 0;
		set_idx();
		Off_x = Off_y = Vel_x = Vel_y = 0;
		frame_at(Rail_s, &tpos, &m, &tseg);
		obj->pos = tpos;
		obj_relink(obj - Objects, tseg);
	}

	// --- speed along the track
	// boost and brake share a gauge that drains while either is held and
	// fills again after; run dry, it has to get to half first
	boost = 0;
	if (keyd_pressed[KEY_E] || keyd_pressed[KEY_LSHIFT] || keyd_pressed[KEY_RSHIFT]) boost += F1_0;
	if (keyd_pressed[KEY_Q]) boost -= F1_0;
	if (Hold_index >= 0 && target_alive() && Rail_s >= Track[Hold_index].dist)
		boost = 0;	// stopped at the reactor
	if (boost && !Boost_spent) {
		Boost_gauge -= FrameTime / BOOST_TIME;
		if (Boost_gauge <= 0) {
			Boost_gauge = 0;
			Boost_spent = 1;
		}
	} else {
		boost = 0;
		Boost_gauge += FrameTime / BOOST_REFILL;
		if (Boost_gauge > F1_0) Boost_gauge = F1_0;
		if (Boost_gauge >= F1_0 / 2) Boost_spent = 0;
	}
	target_speed = boost > 0 ? BOOST_SPEED : boost < 0 ? BRAKE_SPEED : BASE_SPEED;
	if (Hold_index >= 0 && !target_alive() && Rail_s >= Track[Hold_index].dist && Fuelcen_seconds_left > 0) {
		// escape: fast enough to make the exit with time to spare
		fix left = Track[Track_n - 1].dist - Rail_s;
		fix need = fixdiv(left, i2f(Fuelcen_seconds_left) * 55 / 100 + F1_0);
		if (need > target_speed) target_speed = need;
		if (target_speed > BASE_SPEED * 3) target_speed = BASE_SPEED * 3;
		if (!Escape_msg) {
			Escape_msg = 1;
			HUD_init_message("Get to the exit!");
		}
	}
	Speed = approach(Speed, target_speed, i2f(5));
	Rail_s += fixmul(Speed, FrameTime);
	lim = end_dist();
	if (Rail_s >= lim) {
		Rail_s = lim;
		if (Hold_index >= 0 && target_alive() && !Hold_msg) {
			Hold_msg = 1;
			HUD_init_message(Target_type == 2 ? "Destroy the boss!" : "Destroy the reactor!");
		}
	}
	set_idx();
	frame_at(Rail_s, &tpos, &m, &tseg);
	fwd = m.fvec;
	{
		int holding = Hold_index >= 0 && target_alive() && Rail_s >= Track[Hold_index].dist - i2f(30);
		Hold_blend += fixmul(holding ? F1_0 : -F1_0, FrameTime);
		if (Hold_blend < 0) Hold_blend = 0;
		if (Hold_blend > F1_0 * 7 / 10) Hold_blend = F1_0 * 7 / 10;
	}

	// --- sliding inside the tunnel
	{
		int kx = (keyd_pressed[KEY_D] || keyd_pressed[KEY_RIGHT]) - (keyd_pressed[KEY_A] || keyd_pressed[KEY_LEFT]);
		int ky = (keyd_pressed[KEY_W] || keyd_pressed[KEY_UP]) - (keyd_pressed[KEY_S] || keyd_pressed[KEY_DOWN]);
		in_x = i2f(kx);
		in_y = i2f(ky);
		if (platform_gamepad_stick(0, &sx, &sy)) {
			in_x += fl2f(sx);
			in_y -= fl2f(sy);
		}
		if (Rails_invert_y)
			in_y = -in_y;
		if (in_x > F1_0) in_x = F1_0;
		if (in_x < -F1_0) in_x = -F1_0;
		if (in_y > F1_0) in_y = F1_0;
		if (in_y < -F1_0) in_y = -F1_0;
	}
	Vel_x = approach(Vel_x, fixmul(in_x, LAT_SPEED), i2f(9));
	Vel_y = approach(Vel_y, fixmul(in_y, LAT_SPEED), i2f(9));
	Off_x += fixmul(Vel_x, FrameTime);
	Off_y += fixmul(Vel_y, FrameTime);
	{
		rail_pt *t = &Track[Rail_idx];
		fix r = obj->size + SHIP_MARGIN;
		fix maxr = t->ext[0] - r, minr = -(t->ext[1] - r);
		fix maxu = t->ext[2] - r, minu = -(t->ext[3] - r);
		if (maxr < 0) maxr = 0;
		if (minr > 0) minr = 0;
		if (maxu < 0) maxu = 0;
		if (minu > 0) minu = 0;
		if (Off_x > maxr) { Off_x = maxr; if (Vel_x > 0) Vel_x = 0; }
		if (Off_x < minr) { Off_x = minr; if (Vel_x < 0) Vel_x = 0; }
		if (Off_y > maxu) { Off_y = maxu; if (Vel_y > 0) Vel_y = 0; }
		if (Off_y < minu) { Off_y = minu; if (Vel_y < 0) Vel_y = 0; }
	}
	want = tpos;
	vm_vec_scale_add2(&want, &m.rvec, Off_x);
	vm_vec_scale_add2(&want, &m.uvec, Off_y);

	// --- move there through the physics (so pickups, bumps and triggers work)
	vm_vec_sub(&d, &want, &obj->pos);
	if (vm_vec_mag_quick(&d) > i2f(40)) {	// far off (stuck, or put back): jump
		obj->pos = tpos;
		obj_relink(obj - Objects, tseg);
		Off_x = Off_y = Vel_x = Vel_y = 0;
		vm_vec_zero(&d);
	}
	if (FrameTime > 0)
		vm_vec_copy_scale(&obj->mtype.phys_info.velocity, &d, fixdiv(F1_0, FrameTime));
	vm_vec_zero(&obj->mtype.phys_info.thrust);
	vm_vec_zero(&obj->mtype.phys_info.rotthrust);
	vm_vec_zero(&obj->mtype.phys_info.rotvel);

	// --- the ship leans into its sliding and banks
	{
		vms_vector f = m.fvec, u = m.uvec;
		fix lx = fixdiv(Vel_x, i2f(160)), ly = fixdiv(Vel_y, i2f(160));
		vm_vec_scale_add2(&f, &m.rvec, lx);
		vm_vec_scale_add2(&f, &m.uvec, ly);
		vm_vec_scale_add2(&u, &m.rvec, -fixdiv(Vel_x, i2f(110)));
		vm_vec_normalize_quick(&f);
		vm_vector_2_matrix(&obj->orient, &f, &u, NULL);
	}

	// The ship can't fly off to an energy centre: below a little energy it
	// slowly gets some back, so the lasers never go quiet for good.
	if (Players[Player_num].energy < ENERGY_FLOOR) {
		Players[Player_num].energy += fixmul(ENERGY_REFILL, FrameTime);
		if (Players[Player_num].energy > ENERGY_FLOOR)
			Players[Player_num].energy = ENERGY_FLOOR;
	}

	doors_and_walls();
	robots_behind(obj, &fwd);
	magnet(obj, &fwd);
	setpiece_frame();

	{	// testing: DFOX_RAILS_LOG=1 logs where the ship is every 2 seconds
		static int log_on = -1;
		static fix last;
		if (log_on < 0)
			log_on = getenv("DFOX_RAILS_LOG") ? 1 : 0;
		if (log_on && (GameTime - last > F1_0 * 2 || GameTime < last)) {
			last = GameTime;
			platform_log("rails: t=%.1f s=%.0f/%.0f idx=%d seg=%d off=%.0f,%.0f speed=%.0f hold=%d target=%d shields=%.0f energy=%.0f weapon=%d tshields=%.0f",
				f2fl(GameTime), f2fl(Rail_s), f2fl(Track[Track_n - 1].dist), Rail_idx, obj->segnum,
				f2fl(Off_x), f2fl(Off_y), f2fl(Speed), Hold_index, target_alive(), f2fl(Players[Player_num].shields),
				f2fl(Players[Player_num].energy), Primary_weapon, target_alive() ? f2fl(Objects[Target_obj].shields) : 0.0f);
		}
	}

	// --- the exit
	if (!Exit_fired && Exit_seg >= 0 && Rail_s >= Track[Track_n - 1].dist - i2f(3) && !target_alive()) {
		Exit_fired = 1;
		check_trigger(&Segments[Exit_seg], Exit_side, obj - Objects);
		platform_log("rails: exit reached (level %d, t=%.1f, endlevel %d)", Current_level_num, f2fl(GameTime), Endlevel_sequence);
	}
	return 1;
}

// Remember where the ship died, to put it back nearby.
void rails_note_death(void)
{
	Death_s = Rail_s;
	Was_dead = 1;
}

// ---------------------------------------------------------------------------
// Camera and crosshair

int rails_camera(vms_vector *eye, vms_matrix *m, int *seg)
{
	object *p = ConsoleObject;
	vms_vector want, look, dir, tpos;
	vms_matrix tm;
	int tseg, pseg;
	fvi_query fq;
	fvi_info hit;

	if (!rails_active() || !Track_n || Player_is_dead || Viewer != ConsoleObject)
		return 0;
	frame_at(Rail_s, &tpos, &tm, &tseg);
	// behind and above the ship, drawn back towards the track's middle so the
	// ship moves about the screen
	want = p->pos;
	{	// a boost pulls the ship away from the camera, a brake lets it catch up
		fix pull = fixmul(fixdiv(Speed - BASE_SPEED, BASE_SPEED), i2f(11));
		if (pull > i2f(11)) pull = i2f(11);
		vm_vec_scale_add2(&want, &tm.fvec, -(CAM_BACK + pull));
	}
	vm_vec_scale_add2(&want, &tm.uvec, CAM_UP + fixmul(CAM_UP * 2, Hold_blend));
	vm_vec_scale_add2(&want, &tm.rvec, -fixmul(Off_x, F1_0 * 35 / 100));
	vm_vec_scale_add2(&want, &tm.uvec, -fixmul(Off_y, F1_0 * 35 / 100));
	// the ship is drawn between game steps (gxframe.c), so it can already be
	// in the next segment: start from the one it is in, or the ray sees a
	// wall right behind it and the camera jumps onto the ship for a frame
	pseg = find_point_seg(&p->pos, p->segnum);
	if (pseg < 0)
		pseg = p->segnum;
	fq.p0 = &p->pos;
	fq.startseg = pseg;
	fq.p1 = &want;
	fq.rad = p->size / 4;
	fq.thisobjnum = p - Objects;
	fq.ignore_obj_list = NULL;
	fq.flags = 0;
	find_vector_intersection(&fq, &hit);
	*eye = hit.hit_pnt;
	*seg = hit.hit_seg >= 0 ? hit.hit_seg : pseg;
	look = p->pos;
	vm_vec_scale_add2(&look, &tm.fvec, i2f(60));
	vm_vec_scale_add2(&look, &tm.rvec, -fixmul(Off_x, F1_0 / 2));
	vm_vec_scale_add2(&look, &tm.uvec, -fixmul(Off_y, F1_0 / 2) + CAM_UP / 2);
	if (Hold_blend > 0 && Target_obj >= 0) {
		// stopped at the reactor / boss: look at it, from higher up
		vms_vector tp = Objects[Target_obj].pos;
		look.x += fixmul(tp.x - look.x, Hold_blend);
		look.y += fixmul(tp.y - look.y, Hold_blend);
		look.z += fixmul(tp.z - look.z, Hold_blend);
	}
	vm_vec_sub(&dir, &look, eye);
	vm_vector_2_matrix(m, &dir, &tm.uvec, NULL);
	Cam_eye = *eye;
	return 1;
}

static int project(vms_vector *p, int *sx, int *sy)
{
	g3s_point pt;
	g3_rotate_point(&pt, p);
	if (pt.p3_z <= F1_0)
		return 0;
	g3_project_point(&pt);
	if (pt.p3_flags & PF_OVERFLOW)
		return 0;
	*sx = f2i(pt.p3_sx);
	*sy = f2i(pt.p3_sy);
	return 1;
}

// After the 3D view is drawn (its projection still set): where the
// crosshair points, and the robot it is on.
void rails_after_render(void)
{
	object *ship = ConsoleObject;
	int cx = grd_curcanv->cv_bitmap.bm_x, cy = grd_curcanv->cv_bitmap.bm_y;
	int w = grd_curcanv->cv_bitmap.bm_w, h = grd_curcanv->cv_bitmap.bm_h;
	vms_vector ahead, ray, end;
	vms_matrix tm;
	int tseg, i, best = -1;
	fix best_d;
	float sx, sy;

	if (!rails_active() || !Track_n || Player_is_dead)
		return;
	if (!project(&ship->pos, &Ship_sx, &Ship_sy))
		Ship_sx = Ship_sy = -1;
	frame_at(Rail_s, &ahead, &tm, &tseg);
	ahead = ship->pos;
	vm_vec_scale_add2(&ahead, &tm.fvec, i2f(120));
	if (!project(&ahead, &Ahead_sx, &Ahead_sy)) {
		Ahead_sx = w / 2;
		Ahead_sy = h / 2;
	}
	Ahead_sx += cx;
	Ahead_sy += cy;
	if (Ret_x < 0) {
		Ret_x = Ahead_sx;
		Ret_y = Ahead_sy;
		Ret_fx = i2f(Ret_x);
		Ret_fy = i2f(Ret_y);
	}

	// move the crosshair: the mouse puts it where it is; the right stick
	// pushes it, and when let go it drifts back to straight ahead
	if (!platform_gamepad_in_use()) {
		platform_get_mouse(&Ret_x, &Ret_y);
		Ret_fx = i2f(Ret_x);
		Ret_fy = i2f(Ret_y);
	} else {
		fix ft = FrameTime > F1_0 / 10 ? F1_0 / 10 : FrameTime;
		if (platform_gamepad_stick(1, &sx, &sy)) {
			Ret_fx += fixmul(fl2f(sx) * w, ft) * 11 / 10;
			Ret_fy += fixmul(fl2f(sy) * h, ft) * 11 / 10;
			Pad_idle = 0;
		} else {
			Pad_idle += ft;
			if (Pad_idle > F1_0 / 2) {
				Ret_fx += fixmul(i2f(Ahead_sx) - Ret_fx, ft * 3);
				Ret_fy += fixmul(i2f(Ahead_sy) - Ret_fy, ft * 3);
			}
		}
		Ret_x = f2i(Ret_fx);
		Ret_y = f2i(Ret_fy);
	}
	{	// testing (DFOX_AUTOFIRE): the crosshair on the nearest robot in view
		static int bot = -1;
		if (bot < 0)
			bot = getenv("DFOX_AUTOFIRE") ? 1 : 0;
		if (bot) {
			fix bd = i2f(350);
			int bx = Ahead_sx, by = Ahead_sy;
			for (i = 0; i <= Highest_object_index; i++) {
				object *o = &Objects[i];
				int ox, oy;
				fix d;
				fvi_query fq;
				fvi_info hit;
				if ((o->type != OBJ_ROBOT && o->type != OBJ_CNTRLCEN) || (o->flags & (OF_SHOULD_BE_DEAD | OF_EXPLODING)))
					continue;
				d = vm_vec_dist_quick(&o->pos, &ship->pos);
				if (i == Target_obj)
					d /= 4;		// the reactor or boss first
				if (d > bd || !project(&o->pos, &ox, &oy) || ox < 0 || oy < 0 || ox >= w || oy >= h)
					continue;
				fq.p0 = &ship->pos;
				fq.startseg = ship->segnum;
				fq.p1 = &o->pos;
				fq.rad = 0;
				fq.thisobjnum = ship - Objects;
				fq.ignore_obj_list = NULL;
				fq.flags = FQ_TRANSWALL;
				if (find_vector_intersection(&fq, &hit) != HIT_NONE)
					continue;
				bd = d;
				bx = ox + cx;
				by = oy + cy;
			}
			Ret_x = bx;
			Ret_y = by;
		}
	}
	if (Ret_x < cx) Ret_x = cx;
	if (Ret_x > cx + w - 1) Ret_x = cx + w - 1;
	if (Ret_y < cy) Ret_y = cy;
	if (Ret_y > cy + h - 1) Ret_y = cy + h - 1;
	Ret_fx = i2f(Ret_x);
	Ret_fy = i2f(Ret_y);

	// the point under the crosshair: first wall along the ray from the eye
	g3_point_2_vec(&ray, Ret_x - cx, Ret_y - cy);
	vm_vec_scale_add(&end, &Cam_eye, &ray, i2f(900));
	{
		fvi_query fq;
		fvi_info hit;
		int eseg = find_point_seg(&Cam_eye, ship->segnum);
		Aim_valid = 0;
		if (eseg >= 0) {
			fq.p0 = &Cam_eye;
			fq.startseg = eseg;
			fq.p1 = &end;
			fq.rad = 0;
			fq.thisobjnum = ship - Objects;
			fq.ignore_obj_list = NULL;
			fq.flags = FQ_TRANSWALL;
			find_vector_intersection(&fq, &hit);
			Aim_point = hit.hit_pnt;
			Aim_valid = 1;
		}
	}

	// the track ahead, as dots (Options: Show the track ahead)
	N_guide = 0;
	if (Rails_show_track) {
		int k;
		for (k = 1; k <= GUIDE_DOTS; k++) {
			vms_vector gp;
			vms_matrix gm;
			int gs, gx, gy;
			fix gd = Rail_s + i2f(12) * k;
			if (gd > end_dist())
				break;
			frame_at(gd, &gp, &gm, &gs);
			if (project(&gp, &gx, &gy)) {
				Guide_x[N_guide] = gx + cx;
				Guide_y[N_guide] = gy + cy;
				N_guide++;
			}
		}
	}

	// aim assist: a robot drawn close to the crosshair
	Lock_obj = -1;
	if (Rails_aim_assist) {
		best_d = i2f(w / 22 + 8);
		for (i = 0; i <= Highest_object_index; i++) {
			object *o = &Objects[i];
			int ox, oy;
			fix dd;
			if ((o->type != OBJ_ROBOT && o->type != OBJ_CNTRLCEN) || (o->flags & (OF_SHOULD_BE_DEAD | OF_EXPLODING)))
				continue;
			if (o->type == OBJ_ROBOT && Behind[i])
				continue;
			if (vm_vec_dist_quick(&o->pos, &ship->pos) > i2f(500))
				continue;
			if (!project(&o->pos, &ox, &oy))
				continue;
			ox += cx;
			oy += cy;
			dd = i2f(abs(ox - Ret_x) + abs(oy - Ret_y));
			if (dd < best_d) {
				fvi_query fq;
				fvi_info hit;
				fq.p0 = &ship->pos;
				fq.startseg = ship->segnum;
				fq.p1 = &o->pos;
				fq.rad = 0;
				fq.thisobjnum = ship - Objects;
				fq.ignore_obj_list = NULL;
				fq.flags = FQ_TRANSWALL;
				if (find_vector_intersection(&fq, &hit) != HIT_NONE)
					continue;
				best_d = dd;
				best = i;
			}
		}
		if (best >= 0) {
			Lock_obj = best;
			Lock_sig = Objects[best].signature;
		}
	}
	(void)tseg;
}

// A proximity bomb takes the dropper's speed, and the ship always moves:
// left like that it rode along just in front of the ship. On the rails it is
// tossed well ahead instead, a slow mine that keeps going till it meets
// something: an enemy, or a wall, where it goes off rather than bounce
// about forever.
void rails_launched(object *w, vms_vector *dir)
{
	if (!rails_active() || w->id != PROXIMITY_ID || w->ctype.laser_info.parent_num != ConsoleObject - Objects)
		return;
	vm_vec_copy_scale(&w->mtype.phys_info.velocity, dir, Speed + BOMB_LEAD);
	w->mtype.phys_info.drag = 0;
	w->mtype.phys_info.flags &= ~PF_BOUNCE;
}

void rails_aim(object *obj, vms_vector *pos, int segnum, vms_vector *dir)
{
	vms_vector to;
	(void)segnum;
	if (!rails_active() || obj != ConsoleObject || !Track_n)
		return;
	if (Lock_obj >= 0 && Objects[Lock_obj].signature == Lock_sig && Objects[Lock_obj].type != OBJ_NONE)
		vm_vec_sub(&to, &Objects[Lock_obj].pos, pos);
	else if (Aim_valid)
		vm_vec_sub(&to, &Aim_point, pos);
	else
		return;
	// never backwards
	if (vm_vec_dot(&to, &obj->orient.fvec) <= 0 || vm_vec_mag_quick(&to) < i2f(4))
		return;
	vm_vec_normalize_quick(&to);
	*dir = to;
}

void rails_draw_hud(void)
{
	int x = Ret_x, y = Ret_y, s, g, i;
	if (!rails_active() || !Track_n || Player_is_dead || x < 0)
		return;
	if (N_guide) {
		int r = grd_curcanv->cv_bitmap.bm_w / 400 + 1;
		gr_setcolor(gr_getcolor(10, 24, 31));
		for (i = 0; i < N_guide; i++)
			gr_rect(Guide_x[i] - r, Guide_y[i] - r, Guide_x[i] + r, Guide_y[i] + r);
	}
	s = grd_curcanv->cv_bitmap.bm_w / 60 + 4;	// arm length
	g = s / 3 + 1;					// gap
	if (Lock_obj >= 0)
		gr_setcolor(gr_getcolor(31, 8, 6));
	else
		gr_setcolor(gr_getcolor(8, 31, 8));
	for (i = 0; i < 2; i++) {
		int t = i;	// thickness
		gr_rect(x - s, y - t, x - g, y + t);
		gr_rect(x + g, y - t, x + s, y + t);
		gr_rect(x - t, y - s, x + t, y - g);
		gr_rect(x - t, y + g, x + t, y + s);
	}
	// where the ship's nose points, faint
	if (Ahead_sx >= 0 && (abs(Ahead_sx - x) > s || abs(Ahead_sy - y) > s)) {
		gr_setcolor(gr_getcolor(6, 16, 6));
		gr_rect(Ahead_sx - 1, Ahead_sy - 1, Ahead_sx + 1, Ahead_sy + 1);
	}
	{	// the boost gauge, bottom middle: red while it's run dry
		int cw = grd_curcanv->cv_bitmap.bm_w, ch = grd_curcanv->cv_bitmap.bm_h;
		int w, h, aw, gw = cw / 6, gh = ch / 96 + 2, gx, gy;
		gr_set_curfont(GAME_FONT);
		gr_get_string_size("BOOST", &w, &h, &aw);
		gx = (cw - gw) / 2;
		gy = ch - gh - ch / 60 - 2;
		gr_set_fontcolor(Boost_spent ? gr_getcolor(31, 6, 4) : gr_getcolor(0, 31, 0), -1);
		h = f2i(h * Scale_factor);
		w = f2i(w * Scale_factor);
		gr_scale_printf((cw - w) / 2, gy - h - 4, Scale_factor, Scale_factor, "BOOST");
		gr_setcolor(gr_getcolor(0, 14, 0));
		gr_rect(gx - 2, gy - 2, gx + gw + 2, gy + gh + 2);
		gr_setcolor(gr_getcolor(0, 0, 0));
		gr_rect(gx - 1, gy - 1, gx + gw + 1, gy + gh + 1);
		if (Boost_gauge > F1_0 / 50) {
			gr_setcolor(Boost_spent ? gr_getcolor(31, 6, 4) : gr_getcolor(8, 26, 31));
			gr_rect(gx, gy, gx + fixmul(gw, Boost_gauge), gy + gh);
		}
	}
	if (Hold_index >= 0 && target_alive() && Rail_s >= Track[Hold_index].dist - i2f(2)) {
		int w, h, aw;
		const char *txt = Target_type == 2 ? "DESTROY THE BOSS" : "DESTROY THE REACTOR";
		gr_set_curfont(GAME_FONT);
		gr_set_fontcolor(gr_getcolor(31, 24, 0), -1);
		gr_get_string_size((char *)txt, &w, &h, &aw);
		// (gr_printf draws nothing with this renderer)
		gr_scale_printf((grd_curcanv->cv_bitmap.bm_w - f2i(w * Scale_factor)) / 2, grd_curcanv->cv_bitmap.bm_h / 6,
				Scale_factor, Scale_factor, "%s", txt);
	}
}
