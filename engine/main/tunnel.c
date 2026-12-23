/*
 * DFox: a level rebuilt as one straight tunnel, for the rails.
 *
 * Run right after a level loads (rails mode only). The original mine is
 * used as the blueprint:
 *
 *   1. The route: player start, the key rooms, every hostage, the reactor
 *      (or boss), then the exit, as in rails.c. Each segment is kept the
 *      first time the route reaches it: trips back out of dead ends and the
 *      doubling back after the reactor drop out, so the level reads in one
 *      direction.
 *   2. Each kept segment becomes one slice of the tunnel, as long as the
 *      route through it. Rays from it to the room's walls give the slice's
 *      width and height (rooms are wide, corridors narrow) and its textures
 *      and lighting, wall by wall.
 *   3. The tunnel runs straight. Where the original turns hard it bends,
 *      22.5 degrees at a time over a long arc, never more than 22.5 off its
 *      first heading (so no bend sums past 45); climbs and drops likewise,
 *      by 12 degrees.
 *   4. Robots, powerups, hostages, the reactor, energy centres and matcens
 *      go to the slice of the segment they were in (or the nearest on the
 *      route), at the same place across it as far as the slice allows.
 *      Matcen triggers sit where the route crossed them. The exit door and
 *      the exit tunnel behind it come last.
 *
 * Doors, keys, force fields and breakable walls are gone; nothing else in
 * the mine is touched by the engine's code, which sees an ordinary level.
 */

#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include <string.h>

#include "inferno.h"
#include "game.h"
#include "object.h"
#include "player.h"
#include "gameseg.h"
#include "gameseq.h"
#include "vecmat.h"
#include "fvi.h"
#include "wall.h"
#include "switch.h"
#include "fuelcen.h"
#include "robot.h"
#include "powerup.h"
#include "ai.h"
#include "args.h"
#include "newdemo.h"

#include "rails.h"
#include "piggy.h"
#include "textures.h"
#include "bm.h"

extern void platform_log(const char *fmt, ...);

#define MAX_SLICES	(MAX_SEGMENTS - 8)
#define TILE		20.0f		// world units per texture repeat
#define RAY_MAX		70.0f
#define MIN_HW		10.0f
#define MAX_HW		45.0f
#define MIN_HH		9.0f
#define MAX_HH		32.0f
#define YAW_STEP	(22.5f * 3.14159265f / 180.0f)
#define PITCH_STEP	(12.0f * 3.14159265f / 180.0f)
#define BEND_LEN	110.0f		// a bend's arc: one step over this far
#define MAP_HOPS	4		// objects this many segments off the route still come

typedef struct { float x, y, z; } v3;

static v3 v3_of(vms_vector *v) { v3 r = { f2fl(v->x), f2fl(v->y), f2fl(v->z) }; return r; }
static vms_vector vms_of(v3 a) { vms_vector r; r.x = fl2f(a.x); r.y = fl2f(a.y); r.z = fl2f(a.z); return r; }
static v3 add(v3 a, v3 b) { v3 r = { a.x + b.x, a.y + b.y, a.z + b.z }; return r; }
static v3 sub(v3 a, v3 b) { v3 r = { a.x - b.x, a.y - b.y, a.z - b.z }; return r; }
static v3 mul(v3 a, float k) { v3 r = { a.x * k, a.y * k, a.z * k }; return r; }
static float dot(v3 a, v3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
// Descent's cross product (vm_vec_crossprod): rvec = uvec x fvec
static v3 cross(v3 a, v3 b) { v3 r = { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; return r; }
static float len(v3 a) { return sqrtf(dot(a, a)); }
static v3 norm(v3 a) { float l = len(a); return l > 1e-6f ? mul(a, 1.0f / l) : a; }
static float clampf(float x, float a, float b) { return x < a ? a : x > b ? b : x; }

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

typedef struct {
	short orig;		// segment it stands for
	float len, hw, hh;	// length, half width, half height
	short tex[4], tex2[4];	// walls: 0 right, 1 left, 2 top, 3 bottom
	fix light[4];
	// walls with an overlay (screens, signs): the side it came from, its
	// corners in the old frame (along, across) and their texture coordinates
	char fit[4];
	int src[4];		// that side, as segment * 6 + side
	float fa[4][4], fb[4][4];
	fix fu[4][4], fv[4][4];
	fix static_light;
	ubyte special;
	byte matcen;		// original matcen number (robot makers)
	v3 oc, of, ou, orr;	// where it was: centre and frame
	float yaw, pitch;	// heading in the tunnel
	float d[4];		// rays to the room's walls, before clamping
	float in[4];		// a pillar or ledge: the wall this far in
	char face;		// the short slice in front of or behind one
} slice;

typedef struct {
	short slice;		// -1: dropped
	float x, y, z;		// offset in the old frame (right, up, forward)
} obj_map;

static slice S[MAX_SLICES];
static int N_s;
static short Slice_of[MAX_SEGMENTS];
static obj_map Om[MAX_OBJECTS];
static int Tunnel_ok;
static int Tunnel_reactor_slice = -1, Tunnel_exit_slice = -1;
static v3 Ring_c[MAX_SLICES + 1];
static float Ring_hw[MAX_SLICES + 1], Ring_hh[MAX_SLICES + 1], Ring_d[MAX_SLICES + 1];
static float Ring_e[MAX_SLICES + 1][4];	// corner reach: right, left, top, bottom (as drawn)
static float Ring_w[MAX_SLICES + 1][4];	// way along each of those walls' own surface (really right, left)
static float Run_start[4][MAX_SLICES], Run_rate[4][MAX_SLICES];	// see lay_runs
static int N_obstacles;
static int N_ring;

int tunnel_active(void) { return Tunnel_ok; }

// The track's way through the tunnel: ring centres, first to the exit door.
int tunnel_path(vms_vector *out, short *seg, int max)
{
	int i, n = 0;
	if (!Tunnel_ok)
		return 0;
	for (i = 0; i <= Tunnel_exit_slice + 1 && i < N_ring && n < max; i++) {
		v3 p = Ring_c[i];
		if (i == 0)	// start a little into the first slice
			p = add(Ring_c[0], mul(sub(Ring_c[1], Ring_c[0]), 0.3f));
		out[n] = vms_of(p);
		seg[n] = i == 0 ? 0 : i - 1;
		n++;
	}
	return n;
}

int tunnel_reactor_slice(void) { return Tunnel_ok ? Tunnel_reactor_slice : -1; }

// ---------------------------------------------------------------------------
// The route through the original mine

static float Dist[MAX_SEGMENTS];
static short Prev[MAX_SEGMENTS];
static char Done[MAX_SEGMENTS];
static v3 Centers[MAX_SEGMENTS];

static int passable(int s, int side)
{
	segment *seg = &Segments[s];
	int w = seg->sides[side].wall_num;
	if (seg->children[side] < 0)
		return 0;
	if (w < 0)
		return 1;
	switch (Walls[w].type) {
	case WALL_OPEN: case WALL_ILLUSION: case WALL_DOOR: case WALL_BLASTABLE: case WALL_CLOSED:
		return 1;
	}
	return 0;
}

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
			int ch = Segments[best].children[side];
			float d;
			if (!passable(best, side) || Done[ch])
				continue;
			d = len(sub(Centers[ch], Centers[best]));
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
#define MAX_PATH (MAX_SEGMENTS * 4)
static short Path[MAX_PATH];
static int N_path;
static int Leg1_end;		// Path index of the target

static void append_route(int to)
{
	static short tmp[MAX_SEGMENTS];
	int m, k;
	if (N_path && Path[N_path - 1] == to)
		return;
	m = route(Path[N_path - 1], to, tmp, MAX_SEGMENTS);
	for (k = 1; k < m && N_path < MAX_PATH; k++)
		Path[N_path++] = tmp[k];
}

// ---------------------------------------------------------------------------
// Measuring a slice in the original mine

static float ray(v3 from, int seg, v3 dir, short *tex, short *tex2, fix *light, int *src_seg, int *src_side)
{
	fvi_query fq;
	fvi_info hit;
	vms_vector p0 = vms_of(from), p1 = vms_of(add(from, mul(dir, RAY_MAX)));
	fq.p0 = &p0;
	fq.startseg = seg;
	fq.p1 = &p1;
	fq.rad = 0;
	fq.thisobjnum = -1;
	fq.ignore_obj_list = NULL;
	fq.flags = 0;
	if (find_vector_intersection(&fq, &hit) == HIT_WALL && hit.hit_seg >= 0 && hit.hit_side >= 0) {
		side *sd = &Segments[hit.hit_seg].sides[hit.hit_side];
		int k;
		fix l = 0;
		*tex = sd->tmap_num;
		*tex2 = sd->tmap_num2;
		for (k = 0; k < 4; k++)
			l += sd->uvls[k].l / 4;
		*light = l;
		*src_seg = hit.hit_seg;
		*src_side = hit.hit_side;
		return f2fl(vm_vec_dist(&hit.hit_pnt, &p0));
	}
	return RAY_MAX;
}

// The side of segment s whose outward direction is closest to dir: its
// texture, for walls no ray found.
static void nearest_side_tex(int s, v3 dir, short *tex, short *tex2, fix *light, int *src_side)
{
	int side, best = 0, k;
	float bd = -2;
	v3 c = seg_center(s);
	for (side = 0; side < MAX_SIDES_PER_SEGMENT; side++) {
		float d = dot(norm(sub(side_center(s, side), c)), dir);
		if (d > bd && Segments[s].children[side] < 0) {
			bd = d;
			best = side;
		}
	}
	*tex = Segments[s].sides[best].tmap_num;
	*tex2 = Segments[s].sides[best].tmap_num2;
	*light = 0;
	for (k = 0; k < 4; k++)
		*light += Segments[s].sides[best].uvls[k].l / 4;
	*src_side = best;
}

// An overlay is drawn to fit its side: remember that side's corners and
// texture coordinates, to lay it on the new wall the same way round.
static void keep_fit(slice *sl, int k, int seg, int sidenum)
{
	side *sd = &Segments[seg].sides[sidenum];
	v3 c = side_center(seg, sidenum), across = k < 2 ? sl->ou : sl->orr;
	int j;
	sl->fit[k] = 1;
	sl->src[k] = seg * 6 + sidenum;
	for (j = 0; j < 4; j++) {
		v3 p = v3_of(&Vertices[Segments[seg].verts[Side_to_verts[sidenum][j]]]);
		sl->fa[k][j] = dot(sub(p, c), sl->of);
		sl->fb[k][j] = dot(sub(p, c), across);
		sl->fu[k][j] = sd->uvls[j].u;
		sl->fv[k][j] = sd->uvls[j].v;
	}
}

static void measure(slice *sl, int pidx)
{
	int s = sl->orig, prev = pidx > 0 ? Path[pidx - 1] : -1, next = pidx + 1 < N_path ? Path[pidx + 1] : -1;
	int in_side = prev >= 0 ? connect_side(s, prev) : -1, out_side = next >= 0 ? connect_side(s, next) : -1;
	v3 a, b, up = { 0, 1, 0 }, dirs[4];
	float d[4];
	int k;

	sl->oc = seg_center(s);
	a = in_side >= 0 ? side_center(s, in_side) : sl->oc;
	b = out_side >= 0 ? side_center(s, out_side) : sl->oc;
	if (len(sub(b, a)) < 2.0f) {	// a dead end or the last: front to back
		a = side_center(s, WFRONT);
		b = side_center(s, WBACK);
		if (in_side >= 0)
			b = add(sl->oc, sub(sl->oc, side_center(s, in_side)));
	}
	sl->len = clampf(len(sub(b, a)), 8.0f, 40.0f);
	sl->of = norm(sub(b, a));
	if (fabsf(sl->of.y) > 0.85f)
		up = norm(sub(side_center(s, WTOP), side_center(s, WBOTTOM)));
	up = sub(up, mul(sl->of, dot(up, sl->of)));
	if (len(up) < 1e-3f)
		up = (v3){ 1, 0, 0 };
	sl->ou = norm(up);
	sl->orr = cross(sl->ou, sl->of);

	dirs[0] = sl->orr;
	dirs[1] = mul(sl->orr, -1);
	dirs[2] = sl->ou;
	dirs[3] = mul(sl->ou, -1);
	for (k = 0; k < 4; k++) {
		int hs = s, hside = 0;
		d[k] = ray(sl->oc, s, dirs[k], &sl->tex[k], &sl->tex2[k], &sl->light[k], &hs, &hside);
		if (d[k] >= RAY_MAX) {
			hs = s;
			nearest_side_tex(s, dirs[k], &sl->tex[k], &sl->tex2[k], &sl->light[k], &hside);
		}
		sl->fit[k] = 0;
		if (sl->tex2[k])
			keep_fit(sl, k, hs, hside);
	}
	for (k = 0; k < 4; k++) {
		sl->d[k] = d[k];
		sl->in[k] = 0;
	}
	sl->face = 0;
	sl->hw = clampf((d[0] + d[1]) * 0.5f, MIN_HW, MAX_HW);
	sl->hh = clampf((d[2] + d[3]) * 0.5f, MIN_HH, MAX_HH);
	sl->static_light = Segments[s].static_light;
	sl->special = Segments[s].special;
	sl->matcen = Segments[s].matcen_num;
}

// ---------------------------------------------------------------------------
// The tunnel's heading: straight, bending in steps where the original turns

static void plan_heading(void)
{
	int i, j;
	v3 ref;
	float yaw_state = 0, pitch_state = 0, yaw = 0, pitch = 0, since = 1e9f;
	float ref_pitch;
	static v3 sm[MAX_SLICES];

	// the original's direction, smoothed over about 30 units either way
	for (i = 0; i < N_s; i++) {
		v3 s = { 0, 0, 0 };
		float back = 0, fwd = 0;
		for (j = i; j >= 0 && back < 30.0f; j--) {
			s = add(s, mul(S[j].of, S[j].len));
			back += S[j].len;
		}
		for (j = i + 1; j < N_s && fwd < 30.0f; j++) {
			s = add(s, mul(S[j].of, S[j].len));
			fwd += S[j].len;
		}
		sm[i] = norm(s);
	}
	ref = sm[0];
	ref_pitch = asinf(clampf(ref.y, -1, 1));
	for (i = 0; i < N_s; i++) {
		v3 h = { sm[i].x, 0, sm[i].z }, rh = { ref.x, 0, ref.z };
		float p = asinf(clampf(sm[i].y, -1, 1)), turn = 0, rate, conv;
		int event = 0;
		since += S[i].len;
		if (len(h) > 0.3f && len(rh) > 0.3f) {
			h = norm(h);
			rh = norm(rh);
			turn = atan2f(rh.z * h.x - rh.x * h.z, dot(rh, h));	// + : to the right
		}
		if (fabsf(turn) > 50.0f * 3.14159265f / 180.0f) {
			if (since > 80.0f) {
				float t = yaw_state + (turn > 0 ? YAW_STEP : -YAW_STEP);
				yaw_state = clampf(t, -YAW_STEP, YAW_STEP);
				since = 0;
			}
			event = 1;
		}
		if (fabsf(p - ref_pitch) > 35.0f * 3.14159265f / 180.0f) {
			if (since > 80.0f || event) {
				float t = pitch_state + (p > ref_pitch ? PITCH_STEP : -PITCH_STEP);
				pitch_state = clampf(t, -PITCH_STEP, PITCH_STEP);
				since = 0;
			}
			event = 1;
		}
		if (event) {
			ref = sm[i];
			ref_pitch = p;
		}
		// head for the state along a wide arc; a slice may only turn so far
		// for its width, so it stays convex
		rate = YAW_STEP * S[i].len / BEND_LEN;
		conv = atanf(0.5f * S[i].len / S[i].hw);
		if (rate > conv)
			rate = conv;
		yaw += clampf(yaw_state - yaw, -rate, rate);
		rate = PITCH_STEP * S[i].len / BEND_LEN;
		conv = atanf(0.5f * S[i].len / S[i].hh);
		if (rate > conv)
			rate = conv;
		pitch += clampf(pitch_state - pitch, -rate, rate);
		S[i].yaw = yaw;
		S[i].pitch = pitch;
	}
}

static v3 heading(float yaw, float pitch)
{
	v3 f = { cosf(pitch) * sinf(yaw), sinf(pitch), cosf(pitch) * cosf(yaw) };
	return f;
}

// ---------------------------------------------------------------------------
// Objects: which slice, and where across it

static void map_objects(void)
{
	static short q[MAX_SEGMENTS], hops[MAX_SEGMENTS], near_slice[MAX_SEGMENTS];
	int head = 0, tail = 0, i;
	for (i = 0; i <= Highest_segment_index; i++) {
		near_slice[i] = Slice_of[i];
		hops[i] = Slice_of[i] >= 0 ? 0 : -1;
		if (Slice_of[i] >= 0)
			q[tail++] = i;
	}
	while (head < tail) {
		int s = q[head++], side;
		for (side = 0; side < MAX_SIDES_PER_SEGMENT; side++) {
			int ch = Segments[s].children[side];
			if (ch >= 0 && hops[ch] < 0) {
				hops[ch] = hops[s] + 1;
				near_slice[ch] = near_slice[s];
				q[tail++] = ch;
			}
		}
	}
	for (i = 0; i <= Highest_object_index; i++) {
		object *o = &Objects[i];
		int must = 0, sl;
		v3 d;
		Om[i].slice = -1;
		if (o->type == OBJ_NONE || o->segnum < 0)
			continue;
		if (o->type == OBJ_CNTRLCEN || o->type == OBJ_PLAYER || (o->type == OBJ_ROBOT && Robot_info[o->id].boss_flag))
			must = 1;
		if (o->type != OBJ_ROBOT && o->type != OBJ_POWERUP && o->type != OBJ_HOSTAGE && !must)
			continue;
		if (hops[o->segnum] < 0 || (!must && hops[o->segnum] > MAP_HOPS))
			continue;
		sl = near_slice[o->segnum];
		if (o->type == OBJ_PLAYER)
			sl = 0;
		d = sub(v3_of(&o->pos), S[sl].oc);
		Om[i].slice = sl;
		Om[i].x = dot(d, S[sl].orr);
		Om[i].y = dot(d, S[sl].ou);
		Om[i].z = dot(d, S[sl].of);
	}
	// make room: a slice is at least as big as what stands in it
	for (i = 0; i <= Highest_object_index; i++) {
		object *o = &Objects[i];
		float sz;
		if (Om[i].slice < 0 || o->type == OBJ_PLAYER)
			continue;
		sz = f2fl(o->size);
		if (o->type == OBJ_CNTRLCEN) {
			// on the floor, with room above it to fly over
			slice *sl = &S[Om[i].slice];
			sl->hh = clampf(sl->hh, sz + 10.0f, 60.0f);
			sl->hw = clampf(sl->hw, sz * 1.2f + 6.0f, 70.0f);
			if (sl->hh < sz * 2 + 8.0f)
				sl->hh = sz * 2 + 8.0f;
		} else {
			slice *sl = &S[Om[i].slice];
			if (sl->hw < sz + 3.0f)
				sl->hw = sz + 3.0f;
			if (sl->hh < sz + 3.0f)
				sl->hh = sz + 3.0f;
		}
	}
}


// ---------------------------------------------------------------------------
// Building it

// Descent's segments: front side verts 0-3, back 4-7; side vertex lists in
// Side_to_verts. Which way round right is, the level itself tells.
static int Mirror = 1;

static void find_handedness(void)
{
	int s, plus = 0, minus = 0;
	for (s = 0; s <= Highest_segment_index; s++) {
		v3 r = sub(side_center(s, WRIGHT), side_center(s, WLEFT));
		v3 u = sub(side_center(s, WTOP), side_center(s, WBOTTOM));
		v3 f = sub(side_center(s, WBACK), side_center(s, WFRONT));
		if (dot(cross(u, f), r) > 0)
			plus++;
		else
			minus++;
	}
	Mirror = plus >= minus ? 1 : -1;
}

typedef struct {
	wall w;
	short trig;		// index into New_trig, -1 none
} new_wall;

// Which way each wall's picture lies, as (along the tunnel, across the wall):
// walls (across is up) upright, as seen from inside; the ceiling and floor
// so that they read right to a ship flying in. Right, left, top, bottom.
static const float Pic_right[4][2] = { { -1, 0 }, { 1, 0 }, { 0, 1 }, { 0, 1 } };
static const float Pic_down[4][2] = { { 0, -1 }, { 0, -1 }, { 1, 0 }, { -1, 0 } };

// Where corner k of a tunnel side is: the ring, and -1/1 to the really
// right and to the top.
static int corner_at(int sidenum, int k, int *right, int *top)
{
	int v = Side_to_verts[sidenum][k], c = v & 3;
	*right = ((c == 0 || c == 1) ? 1 : -1) * Mirror;
	*top = (c == 0 || c == 3) ? 1 : -1;
	return v < 4 ? 0 : 1;
}

// How a wall's texture is laid along it: where on the wall (Ring_w) tile 0
// starts and tiles per unit, so that a run of one texture shows whole tiles.
static void lay_runs(int wi, float *start, float *rate)
{
	int i, j, m;
	for (i = 0; i < N_s; i = j) {
		float l, n;
		for (j = i + 1; j < N_s && S[j].tex[wi] == S[i].tex[wi] && !S[j].fit[wi] && !S[i].fit[wi]; j++)
			;
		l = Ring_w[j][wi] - Ring_w[i][wi];
		n = floorf(l / TILE + 0.5f);
		for (m = i; m < j; m++) {
			start[m] = Ring_w[i][wi];
			rate[m] = n >= 1 ? n / l : 1 / TILE;
		}
	}
}

static void set_uv(side *sd, int sidenum, int wi, int slice_i, float start, float rate)
{
	int k;
	float h0 = Ring_e[slice_i][2] + Ring_e[slice_i][3], h1 = Ring_e[slice_i + 1][2] + Ring_e[slice_i + 1][3];
	float h = (h0 + h1) * 0.5f, n = floorf(h / TILE + 0.5f);
	float up_rate = (n < 1 ? 1 : n) / h;	// whole tiles from floor to ceiling
	for (k = 0; k < 4; k++) {
		int right, top, ring = slice_i + corner_at(sidenum, k, &right, &top);
		// not along the tunnel's middle: a wall that steps in or out would
		// have a sliver of texture smeared over the step
		float along = (Ring_w[ring][wi] - start) * rate;
		float x = right * Ring_e[ring][right * Mirror > 0 ? 0 : 1] / TILE;
		float y = top > 0 ? (Ring_e[ring][2] + Ring_e[ring][3]) * up_rate : 0;	// from the floor
		if (sidenum == WFRONT || sidenum == WBACK) {
			sd->uvls[k].u = fl2f(x);
			sd->uvls[k].v = fl2f(-y);
		} else if (wi < 2) {
			sd->uvls[k].u = fl2f(along * Pic_right[wi][0]);
			sd->uvls[k].v = fl2f(-y);
		} else {
			sd->uvls[k].u = fl2f(x);
			sd->uvls[k].v = fl2f(along * Pic_down[wi][0]);
		}
	}
}

// Overlays that are trim, not pictures: light strips, hazard stripes and
// frames down one edge, tubes, arrows, creepers. They have no upright; which
// edge of the wall they're on is what matters.
static int is_trim(int t)
{
	switch (t) {
	case 250: case 251: case 252: case 253:			// strips of lights
	case 279: case 280: case 285: case 286: case 287: case 288: case 292:	// tubes
	case 313: case 314: case 326: case 327: case 338:
		return 1;
	}
	return 0;
}

// Texture coordinates on a side to those in its overlay, turned by rot (as
// texmerge.c does it), and back.
static void to_overlay(int rot, float u, float v, float *ou, float *ov)
{
	*ou = rot == 0 ? u : rot == 1 ? 1 - v : rot == 2 ? 1 - u : v;
	*ov = rot == 0 ? v : rot == 1 ? u : rot == 2 ? 1 - v : 1 - u;
}

static void from_overlay(int rot, float ou, float ov, float *u, float *v)
{
	to_overlay((4 - rot) & 3, ou, ov, u, v);
}

// A wall with an overlay shows as much of it as its old side did, so the
// screen or sign is whole; but upright, whichever way the old side or the
// old room lay. Trim stays on the edge it was on.
static void fit_uv(side *sd, int sidenum, slice *sl, int wi)
{
	int k, old_rot = (sl->tex2[wi] >> 14) & 3, rot = 0;
	float ou[4], ov[4], u0, u1, v0, v1, a[2], b[2];
	for (k = 0; k < 4; k++)
		to_overlay(old_rot, f2fl(sl->fu[wi][k]), f2fl(sl->fv[wi][k]), &ou[k], &ov[k]);
	if (is_trim(sl->tex2[wi] & 0x3fff)) {
		// which way the picture's right pointed, then the turn nearest that
		float du1 = ou[1] - ou[0], du2 = ou[3] - ou[0], dv1 = ov[1] - ov[0], dv2 = ov[3] - ov[0];
		float det = du1 * dv2 - du2 * dv1, best = -1e30f;
		float ra = ((sl->fa[wi][1] - sl->fa[wi][0]) * dv2 - (sl->fa[wi][3] - sl->fa[wi][0]) * dv1) * (det < 0 ? -1 : 1);
		float rb = ((sl->fb[wi][1] - sl->fb[wi][0]) * dv2 - (sl->fb[wi][3] - sl->fb[wi][0]) * dv1) * (det < 0 ? -1 : 1);
		for (k = 0; k < 4; k++) {
			const float *d = (k & 1) ? Pic_down[wi] : Pic_right[wi];
			float sc = (d[0] * ra + d[1] * rb) * (k == 1 || k == 2 ? -1 : 1);
			if (sc > best) {
				best = sc;
				rot = k;
			}
		}
	}
	u0 = u1 = ou[0];
	v0 = v1 = ov[0];
	for (k = 1; k < 4; k++) {
		u0 = fminf(u0, ou[k]);
		u1 = fmaxf(u1, ou[k]);
		v0 = fminf(v0, ov[k]);
		v1 = fmaxf(v1, ov[k]);
	}
	from_overlay(rot, u0, v0, &a[0], &a[1]);
	from_overlay(rot, u1, v1, &b[0], &b[1]);
	u0 = fminf(a[0], b[0]);
	u1 = fmaxf(a[0], b[0]);
	v0 = fminf(a[1], b[1]);
	v1 = fmaxf(a[1], b[1]);
	for (k = 0; k < 4; k++) {
		int right, top;
		float al = corner_at(sidenum, k, &right, &top) ? 1.0f : -1.0f, ac = wi < 2 ? top : right;
		float r = al * Pic_right[wi][0] + ac * Pic_right[wi][1], d = al * Pic_down[wi][0] + ac * Pic_down[wi][1];
		sd->uvls[k].u = fl2f(r > 0 ? u1 : u0);
		sd->uvls[k].v = fl2f(d > 0 ? v1 : v0);
	}
	sd->tmap_num2 = (sl->tex2[wi] & 0x3fff) | (rot << 14);
}

// ---------------------------------------------------------------------------
// Obstacles. Where the original room had a pillar or a ledge right by the
// route (one wall much nearer than the same wall just before and after it),
// that wall stands out into the tunnel along the slice, as a block with
// square ends, in the pillar's own texture. Never more than about half the
// tunnel, never at a bend, near the start, the reactor or the exit.

#define OB_FACE		1.5f		// the block's square ends: short slices

static void insert_slice(int at, slice *src)
{
	int i;
	memmove(&S[at + 1], &S[at], (N_s - at) * sizeof(slice));
	S[at] = *src;
	N_s++;
	for (i = 0; i <= Highest_segment_index; i++)
		if (Slice_of[i] >= at)
			Slice_of[i]++;
	for (i = 0; i <= Highest_object_index; i++)
		if (Om[i].slice >= at)
			Om[i].slice++;
	if (Tunnel_reactor_slice >= at)
		Tunnel_reactor_slice++;
	if (Tunnel_exit_slice >= at)
		Tunnel_exit_slice++;
}

static slice face_of(slice *b)
{
	slice f = *b;
	int k;
	f.len = OB_FACE;
	for (k = 0; k < 4; k++) {
		f.in[k] = 0;
		f.tex2[k] = 0;
		f.fit[k] = 0;
	}
	f.face = 1;
	f.special = 0;
	f.matcen = -1;
	return f;
}

static int steady(int a, int b)
{
	int i;
	for (i = a; i <= b; i++)
		if (fabsf(S[i].yaw - S[a].yaw) > 1e-4f || fabsf(S[i].pitch - S[a].pitch) > 1e-4f)
			return 0;
	return 1;
}

static void place_obstacles(void)
{
	int i, n, k, m;
	float along = 0, last = -1e9f, reactor = -1e9f;
	N_obstacles = 0;
	if (Tunnel_reactor_slice >= 0)	// where the ship stops for the reactor
		for (reactor = 0, i = 0; i < Tunnel_reactor_slice; i++)
			reactor += S[i].len;
	for (i = 0; i < 2 && i < N_s; i++)
		along += S[i].len;
	for (i = 2; i + 3 < N_s && N_s + 2 < MAX_SLICES;) {
		int best_k = -1, best_n = 0;
		float best_in = 0, best_rel = 1;
		if (i + 3 > Tunnel_exit_slice || along < 150.0f || along - last < 160.0f ||
			(along > reactor - 180.0f && along < reactor + 60.0f)) {
			along += S[i].len;
			i++;
			continue;
		}
		for (n = 1; n <= 2; n++) {
			int j = i + n - 1, bad = 0;
			if (j + 2 >= N_s || j + 3 > Tunnel_exit_slice)
				break;
			for (m = i - 2; m <= j + 2; m++)
				if (S[m].face || (m >= i && m <= j && S[m].special))
					bad = 1;
			if (bad || !steady(i - 1, j + 1))
				continue;
			for (k = 0; k < 4; k++) {
				float dmax = 0, before, after, base, half, inset, cap, full;
				for (m = i; m <= j; m++)
					if (S[m].d[k] > dmax)
						dmax = S[m].d[k];
				before = fmaxf(S[i - 1].d[k], S[i - 2].d[k]);
				after = fmaxf(S[j + 1].d[k], S[j + 2].d[k]);
				base = fminf(before, after);
				if (dmax > 0.6f * base || base - dmax < 8.0f)
					continue;
				half = k < 2 ? (S[i - 1].hw + S[j + 1].hw) * 0.5f : (S[i - 1].hh + S[j + 1].hh) * 0.5f;
				inset = half - dmax;
				full = 2 * half;
				cap = fminf(0.45f * full, full - 26.0f);
				if (inset > cap)
					inset = cap;
				if (inset < 5.0f)
					continue;
				if (dmax / base < best_rel) {
					best_rel = dmax / base;
					best_k = k;
					best_n = n;
					best_in = inset;
				}
			}
		}
		if (best_k < 0) {
			along += S[i].len;
			i++;
			continue;
		}
		{
			int j = i + best_n - 1;
			float hwb = (S[i - 1].hw + S[j + 1].hw) * 0.5f, hhb = (S[i - 1].hh + S[j + 1].hh) * 0.5f;
			slice f;
			for (m = i; m <= j; m++) {
				if (best_k < 2)
					S[m].hw = hwb;
				else
					S[m].hh = hhb;
				S[m].in[best_k] = best_in;
			}
			f = face_of(&S[j]);
			insert_slice(j + 1, &f);
			f = face_of(&S[i]);
			insert_slice(i, &f);
			N_obstacles++;
			platform_log("tunnel: obstacle at %.0f: %s wall in %.0f of %.0f, %.0f long (it was %.0f away)",
				along, best_k == 0 ? "right" : best_k == 1 ? "left" : best_k == 2 ? "top" : "bottom",
				best_in, best_k < 2 ? 2 * S[i + 1].hw : 2 * S[i + 1].hh, S[i + 1].len * best_n, S[i + 1].d[best_k]);
			last = along;
			for (m = i; m <= j + 2; m++)
				along += S[m].len;
			i = j + 3;
		}
	}
}


static int find_exit(int *eseg, int *eside, int *ewall)
{
	int i;
	for (i = 0; i < Num_walls; i++)
		if (Walls[i].trigger >= 0 && (Triggers[Walls[i].trigger].flags & TRIGGER_EXIT)) {
			*eseg = Walls[i].segnum;
			*eside = Walls[i].sidenum;
			*ewall = i;
			return 1;
		}
	return 0;
}

// Segments from beyond the exit door to the mine's way out (a side with no
// segment, -2), in order.
static int exit_tunnel(int eseg, int eside, short *out, int max)
{
	static short q[MAX_SEGMENTS], par[MAX_SEGMENTS];
	int head = 0, tail = 0, i, c = Segments[eseg].children[eside];
	if (c == -2) {
		return 0;
	}
	if (c < 0)
		return 0;
	for (i = 0; i <= Highest_segment_index; i++)
		par[i] = -2;
	par[c] = -1;
	par[eseg] = eseg;	// don't go back in
	q[tail++] = c;
	while (head < tail) {
		int s = q[head++], side;
		for (side = 0; side < MAX_SIDES_PER_SEGMENT; side++) {
			int ch = Segments[s].children[side];
			if (ch == -2) {
				int n = 0, k;
				for (k = s; k >= 0 && n < max; k = par[k])
					out[n++] = k;
				for (k = 0; k < n / 2; k++) {
					short t = out[k];
					out[k] = out[n - 1 - k];
					out[n - 1 - k] = t;
				}
				return n;
			}
			if (ch >= 0 && par[ch] == -2) {
				par[ch] = s;
				q[tail++] = ch;
			}
		}
	}
	return 0;
}

int tunnel_build(void)
{
	int i, k, start, target_seg = -1, target_obj = -1, eseg = -1, eside = -1, ewall = -1;
	int way[MAX_WAY], n_way = 0, n_tun;
	static short tun[MAX_SEGMENTS];
	static matcen_info old_matcen[MAX_ROBOT_CENTERS];
	static trigger old_trig[MAX_TRIGGERS];
	static wall old_wall[MAX_WALLS];
	static short old_wall_seg_side_child[MAX_WALLS];
	int old_num_walls = Num_walls, old_num_trig = Num_triggers, old_num_matcen = Num_robot_centers;
	int exit_child_wall = -1;
	short exit_out_tex = 0;
	static new_wall nw[MAX_WALLS];
	static trigger nt[MAX_TRIGGERS];
	int n_nw = 0, n_nt = 0;

	Tunnel_ok = 0;
	if (!ConsoleObject || Highest_segment_index < 1)
		return 0;

	for (i = 0; i <= Highest_segment_index; i++) {
		Centers[i] = seg_center(i);
		Slice_of[i] = -1;
	}
	find_handedness();

	// ---- the route ----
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
	for (i = 0; i <= Highest_object_index; i++)
		if (Objects[i].type == OBJ_CNTRLCEN) {
			target_obj = i;
			break;
		}
	if (target_obj < 0)
		for (i = 0; i <= Highest_object_index; i++)
			if (Objects[i].type == OBJ_ROBOT && Robot_info[Objects[i].id].boss_flag) {
				target_obj = i;
				break;
			}
	find_exit(&eseg, &eside, &ewall);
	if (target_obj >= 0) {
		target_seg = Objects[target_obj].segnum;
		way[n_way++] = target_seg;
	}
	for (i = 0; i <= Highest_object_index && n_way < MAX_WAY; i++) {
		object *o = &Objects[i];
		int j, best_j = -1, last = target_obj >= 0 ? n_way - 1 : n_way;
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
	N_path = 0;
	Path[N_path++] = start;
	for (i = 1; i < n_way; i++)
		append_route(way[i]);
	Leg1_end = N_path - 1;
	if (eseg >= 0)
		append_route(eseg);
	n_tun = eseg >= 0 ? exit_tunnel(eseg, eside, tun, 64) : 0;

	// ---- slices: each segment once, the target at the end of the way in,
	// the exit door and its tunnel last ----
	N_s = 0;
	{
		static char skip[MAX_SEGMENTS];
		memset(skip, 0, sizeof(skip));
		if (eseg >= 0)
			skip[eseg] = 1;
		for (k = 0; k < n_tun; k++)
			skip[tun[k]] = 1;
		if (target_seg >= 0)
			skip[target_seg] = 1;
		for (i = 0; i < N_path && N_s < MAX_SLICES - n_tun - 2; i++) {
			int s = Path[i];
			if (i == Leg1_end && target_seg >= 0 && Slice_of[s] < 0) {
				Slice_of[s] = N_s;
				S[N_s].orig = s;
				measure(&S[N_s], i);
				Tunnel_reactor_slice = N_s;
				N_s++;
				continue;
			}
			if (skip[s] || Slice_of[s] >= 0)
				continue;
			Slice_of[s] = N_s;
			S[N_s].orig = s;
			measure(&S[N_s], i);
			N_s++;
		}
		if (target_seg < 0)
			Tunnel_reactor_slice = -1;
		if (eseg >= 0 && Slice_of[eseg] < 0) {
			Slice_of[eseg] = N_s;
			S[N_s].orig = eseg;
			measure(&S[N_s], N_path - 1);
			N_s++;
		}
		Tunnel_exit_slice = N_s - 1;
		for (k = 0; k < n_tun && N_s < MAX_SLICES; k++) {
			if (Slice_of[tun[k]] >= 0)
				continue;
			Slice_of[tun[k]] = N_s;
			S[N_s].orig = tun[k];
			{	// no route through these: front to back of the segment
				int save = N_path;
				N_path = 0;
				measure(&S[N_s], 0);
				N_path = save;
			}
			N_s++;
		}
	}
	if (N_s < 3 || eseg < 0) {
		platform_log("tunnel: level %d not rebuilt (%d slices, exit %d)", Current_level_num, N_s, eseg);
		return 0;
	}

	map_objects();
	plan_heading();
	place_obstacles();

	// ---- what has to survive the rebuild ----
	memcpy(old_matcen, RobotCenters, sizeof(old_matcen));
	memcpy(old_trig, Triggers, sizeof(old_trig));
	memcpy(old_wall, Walls, sizeof(old_wall));
	for (i = 0; i < old_num_walls; i++)
		old_wall_seg_side_child[i] = Segments[Walls[i].segnum].children[Walls[i].sidenum];
	if (ewall >= 0) {
		int c = Segments[eseg].children[eside];
		if (c >= 0) {
			int cs = find_connect_side(&Segments[eseg], &Segments[c]);
			if (cs >= 0)
				exit_child_wall = Segments[c].sides[cs].wall_num;
		}
	}
	if (n_tun > 0) {
		int last = tun[n_tun - 1], side;
		for (side = 0; side < MAX_SIDES_PER_SEGMENT; side++)
			if (Segments[last].children[side] == -2)
				exit_out_tex = Segments[last].sides[side].tmap_num;
	}

	// objects that don't come along go now, while the old mine still holds them
	for (i = 0; i <= Highest_object_index; i++) {
		object *o = &Objects[i];
		if (o->type == OBJ_NONE)
			continue;
		if (Om[i].slice < 0 && o->type != OBJ_PLAYER) {
			obj_delete(i);
			continue;
		}
		if (o->type == OBJ_POWERUP && (o->id == POW_KEY_BLUE || o->id == POW_KEY_RED || o->id == POW_KEY_GOLD))
			obj_delete(i);
		else if (o->type == OBJ_ROBOT && o->contains_type == OBJ_POWERUP &&
			(o->contains_id == POW_KEY_BLUE || o->contains_id == POW_KEY_RED || o->contains_id == POW_KEY_GOLD))
			o->contains_count = 0;
	}

	// matcen triggers: where the route crossed them
	for (i = 0; i < old_num_walls; i++) {
		trigger *t;
		int sl, j, w = -1;
		if (old_wall[i].trigger < 0 || old_wall[i].trigger >= old_num_trig)
			continue;
		t = &old_trig[(int)old_wall[i].trigger];
		if (!(t->flags & TRIGGER_MATCEN))
			continue;
		sl = Slice_of[old_wall[i].segnum];
		if (sl < 0)
			sl = Slice_of[old_wall_seg_side_child[i] >= 0 ? old_wall_seg_side_child[i] : 0];
		if (sl < 0 || sl >= Tunnel_exit_slice)
			continue;
		for (j = 0; j < n_nw; j++)
			if (nw[j].w.segnum == sl && nw[j].w.sidenum == WBACK)
				w = j;
		if (w < 0) {
			if (n_nw >= MAX_WALLS - 4 || n_nt >= MAX_TRIGGERS - 2)
				continue;
			w = n_nw++;
			memset(&nw[w], 0, sizeof(nw[w]));
			nw[w].w.segnum = sl;
			nw[w].w.sidenum = WBACK;
			nw[w].w.type = WALL_OPEN;
			nw[w].w.clip_num = -1;
			nw[w].w.linked_wall = -1;
			nw[w].w.trigger = n_nt;
			nw[w].trig = n_nt;
			nt[n_nt] = *t;
			nt[n_nt].num_links = 0;
			n_nt++;
		}
		for (j = 0; j < t->num_links; j++) {
			int ms = t->seg[j], msl = ms >= 0 && ms <= Highest_segment_index ? Slice_of[ms] : -1;
			trigger *n = &nt[nw[w].trig];
			int dup = 0, m;
			if (msl < 0 || S[msl].special != SEGMENT_IS_ROBOTMAKER)
				continue;
			for (m = 0; m < n->num_links; m++)
				if (n->seg[m] == msl)
					dup = 1;
			if (!dup && n->num_links < MAX_WALLS_PER_LINK) {
				n->seg[n->num_links] = msl;
				n->side[n->num_links] = 0;
				n->num_links++;
			}
		}
	}
	// exit door and its other half
	{
		int w = n_nw++, t = n_nt++;
		memset(&nw[w], 0, sizeof(nw[w]));
		nw[w].w = old_wall[ewall];
		nw[w].w.segnum = Tunnel_exit_slice;
		nw[w].w.sidenum = WBACK;
		nw[w].w.trigger = t;
		nw[w].w.keys = KEY_NONE;
		nw[w].w.flags &= ~WALL_DOOR_LOCKED;
		nw[w].trig = t;
		nt[t] = old_trig[(int)old_wall[ewall].trigger];
		nt[t].num_links = 0;
		if (exit_child_wall >= 0 && Tunnel_exit_slice + 1 < N_s) {
			int w2 = n_nw++;
			nw[w2].w = old_wall[exit_child_wall];
			nw[w2].w.segnum = Tunnel_exit_slice + 1;
			nw[w2].w.sidenum = WFRONT;
			nw[w2].w.trigger = -1;
			nw[w2].w.keys = KEY_NONE;
			nw[w2].w.flags &= ~WALL_DOOR_LOCKED;
			nw[w2].trig = -1;
		}
	}

	// ---- rings: where each slice starts and ends ----
	{
		v3 p = { 0, 0, 0 };
		float dist = 0;
		for (i = 0; i <= N_s; i++) {
			int a = i > 0 ? i - 1 : 0, b = i < N_s ? i : N_s - 1;
			Ring_hw[i] = (S[a].hw + S[b].hw) * 0.5f;
			Ring_hh[i] = (S[a].hh + S[b].hh) * 0.5f;
			{	// a block's wall comes in at both its ends
				float in[4];
				for (k = 0; k < 4; k++)
					in[k] = fmaxf(S[a].in[k], S[b].in[k]);
				Ring_e[i][0] = Ring_hw[i] - in[Mirror > 0 ? 0 : 1];
				Ring_e[i][1] = Ring_hw[i] - in[Mirror > 0 ? 1 : 0];
				Ring_e[i][2] = Ring_hh[i] - in[2];
				Ring_e[i][3] = Ring_hh[i] - in[3];
			}
			Ring_c[i] = p;
			Ring_d[i] = dist;
			if (i < N_s) {
				p = add(p, mul(heading(S[i].yaw, S[i].pitch), S[i].len));
				dist += S[i].len;
			}
		}
		N_ring = N_s + 1;
	}

	// ---- the new mine ----
	Num_vertices = 4 * N_ring;
	for (i = 0; i < N_ring; i++) {
		int a = i > 0 ? i - 1 : 0, b = i < N_s ? i : N_s - 1;
		float yaw = (S[a].yaw + S[b].yaw) * 0.5f, pitch = (S[a].pitch + S[b].pitch) * 0.5f;
		v3 f = heading(yaw, pitch), u = { -sinf(pitch) * sinf(yaw), cosf(pitch), -sinf(pitch) * cosf(yaw) };
		v3 r = mul(cross(u, f), (float)Mirror);
		v3 c = Ring_c[i];
		float *e = Ring_e[i];
		Vertices[4 * i + 0] = vms_of(add(c, add(mul(u, e[2]), mul(r, e[0]))));	// top right
		Vertices[4 * i + 1] = vms_of(add(c, add(mul(u, -e[3]), mul(r, e[0]))));	// bottom right
		Vertices[4 * i + 2] = vms_of(add(c, add(mul(u, -e[3]), mul(r, -e[1]))));	// bottom left
		Vertices[4 * i + 3] = vms_of(add(c, add(mul(u, e[2]), mul(r, -e[1]))));	// top left
	}
	Highest_vertex_index = Num_vertices - 1;
	memset(Ring_w[0], 0, sizeof(Ring_w[0]));
	for (i = 1; i < N_ring; i++) {
		static const int corner[4][2] = { { 0, 1 }, { 2, 3 }, { 0, 3 }, { 1, 2 } };	// right, left, top, bottom
		for (k = 0; k < 4; k++) {
			float l = 0;
			int c;
			for (c = 0; c < 2; c++)
				l += 0.5f * len(sub(v3_of(&Vertices[4 * i + corner[k][c]]), v3_of(&Vertices[4 * (i - 1) + corner[k][c]])));
			Ring_w[i][Mirror < 0 && k < 2 ? 1 - k : k] = Ring_w[i - 1][Mirror < 0 && k < 2 ? 1 - k : k] + l;
		}
	}
	for (k = 0; k < 4; k++)
		lay_runs(k, Run_start[k], Run_rate[k]);

	fuelcen_reset();
	for (i = 0; i < N_s; i++) {
		segment *sp = &Segments[i];
		int sn;
		memset(sp, 0, sizeof(*sp));
		for (k = 0; k < 4; k++) {
			sp->verts[k] = 4 * i + k;
			sp->verts[4 + k] = 4 * (i + 1) + k;
		}
		for (sn = 0; sn < MAX_SIDES_PER_SEGMENT; sn++) {
			side *sd = &sp->sides[sn];
			int wi = sn == WRIGHT ? 0 : sn == WLEFT ? 1 : sn == WTOP ? 2 : sn == WBOTTOM ? 3 : 0;
			// mirrored mines: the walls follow where they are, not the name
			if (Mirror < 0 && (sn == WRIGHT || sn == WLEFT))
				wi = sn == WRIGHT ? 1 : 0;
			sp->children[sn] = -1;
			sd->wall_num = -1;
			sd->tmap_num = S[i].tex[wi];
			sd->tmap_num2 = S[i].tex2[wi];
			for (k = 0; k < 4; k++)
				sd->uvls[k].l = S[i].light[wi];
			set_uv(sd, sn, wi, i, Run_start[wi][i], Run_rate[wi][i]);
			if (S[i].fit[wi] && sn != WFRONT && sn != WBACK) {
				// shown once: not again where the slice before had the same side
				if (i > 0 && S[i - 1].fit[wi] && S[i - 1].src[wi] == S[i].src[wi])
					sd->tmap_num2 = 0;
				else
					fit_uv(sd, sn, &S[i], wi);
			}
		}
		if (i > 0)
			sp->children[WFRONT] = i - 1;
		if (i + 1 < N_s)
			sp->children[WBACK] = i + 1;
		else
			sp->children[WBACK] = -2;	// the way out of the mine
		if (i + 1 == N_s && exit_out_tex)
			sp->sides[WBACK].tmap_num = exit_out_tex;
		sp->objects = -1;
		sp->static_light = S[i].static_light;
		sp->special = SEGMENT_IS_NOTHING;
		sp->matcen_num = -1;
	}
	Num_segments = N_s;
	Highest_segment_index = N_s - 1;
	for (i = N_s; i < MAX_SEGMENTS; i++) {
		Segments[i].objects = -1;
		for (k = 0; k < MAX_SIDES_PER_SEGMENT; k++)
			Segments[i].children[k] = -1;
	}

	// walls and triggers
	for (i = 0; i < n_nw; i++) {
		Walls[i] = nw[i].w;
		Walls[i].trigger = nw[i].trig;
		Walls[i].linked_wall = -1;
		Segments[Walls[i].segnum].sides[Walls[i].sidenum].wall_num = i;
	}
	Num_walls = n_nw;
	reset_walls();
	for (i = 0; i < n_nt; i++)
		Triggers[i] = nt[i];
	Num_triggers = n_nt;
	Num_open_doors = 0;
	ControlCenterTriggers.num_links = 0;

	validate_segment_all();

	// energy centres, repair centres, robot makers (with their robots)
	for (i = 0; i < N_s; i++) {
		int sp = S[i].special;
		if (sp == SEGMENT_IS_FUELCEN || sp == SEGMENT_IS_REPAIRCEN || sp == SEGMENT_IS_CONTROLCEN) {
			fuelcen_activate(&Segments[i], sp);
		} else if (sp == SEGMENT_IS_ROBOTMAKER && S[i].matcen >= 0 && S[i].matcen < old_num_matcen) {
			int m;
			fuelcen_activate(&Segments[i], sp);
			m = Segments[i].matcen_num;
			RobotCenters[m].robot_flags = old_matcen[(int)S[i].matcen].robot_flags;
			RobotCenters[m].hit_points = old_matcen[(int)S[i].matcen].hit_points;
			RobotCenters[m].interval = old_matcen[(int)S[i].matcen].interval;
		}
	}
	// trigger links to robot makers that didn't make it
	for (i = 0; i < Num_triggers; i++) {
		int j, n = 0;
		for (j = 0; j < Triggers[i].num_links; j++)
			if (Segments[Triggers[i].seg[j]].special == SEGMENT_IS_ROBOTMAKER) {
				Triggers[i].seg[n] = Triggers[i].seg[j];
				Triggers[i].side[n] = Triggers[i].side[j];
				n++;
			}
		Triggers[i].num_links = n;
	}

	// ---- objects into their slices ----
	for (i = 0; i < MAX_OBJECTS; i++)
		Objects[i].next = Objects[i].prev = -1;
	for (i = 0; i <= Highest_object_index; i++) {
		object *o = &Objects[i];
		int sl;
		float yaw, pitch, sz, mx, my, mz, mx2, my2;
		v3 f, u, r, c, p;
		if (o->type == OBJ_NONE)
			continue;
		sl = Om[i].slice >= 0 ? Om[i].slice : 0;
		yaw = S[sl].yaw;
		pitch = S[sl].pitch;
		f = heading(yaw, pitch);
		u = (v3){ -sinf(pitch) * sinf(yaw), cosf(pitch), -sinf(pitch) * cosf(yaw) };
		r = cross(u, f);
		c = mul(add(Ring_c[sl], Ring_c[sl + 1]), 0.5f);
		sz = f2fl(o->size);
		// clear of a block's wall too: mx / my the + side, mx2 / my2 the -
		mx = S[sl].hw - S[sl].in[0] - sz - 1.5f;
		mx2 = S[sl].hw - S[sl].in[1] - sz - 1.5f;
		my = S[sl].hh - S[sl].in[2] - sz - 1.5f;
		my2 = S[sl].hh - S[sl].in[3] - sz - 1.5f;
		mz = S[sl].len * 0.5f - 1.0f;
		if (mx < 0) mx = 0;
		if (mx2 < 0) mx2 = 0;
		if (my < 0) my = 0;
		if (my2 < 0) my2 = 0;
		if (mz < 0) mz = 0;
		if (o->type == OBJ_PLAYER) {
			p = add(Ring_c[0], mul(sub(Ring_c[1], Ring_c[0]), 0.3f));
		} else if (o->type == OBJ_CNTRLCEN) {
			p = add(c, mul(u, -(S[sl].hh - sz - 0.5f)));
		} else {
			p = add(c, add(mul(r, clampf(Om[i].x, -mx2, mx)),
				add(mul(u, clampf(Om[i].y, -my2, my)), mul(f, clampf(Om[i].z, -mz, mz)))));
		}
		o->pos = vms_of(p);
		o->last_pos = o->pos;
		{
			vms_vector fv = vms_of(o->type == OBJ_PLAYER ? f : mul(f, -1)), uv = vms_of(u);
			vm_vector_2_matrix(&o->orient, &fv, &uv, NULL);
		}
		o->segnum = -1;
		{
			int s = find_point_seg(&o->pos, sl);
			obj_link(i, s >= 0 ? s : sl);
		}
	}

	Tunnel_ok = 1;
	platform_log("tunnel: level %d: %d slices (%d of the route's %d segments, exit tunnel %d), %.0f units, target slice %d, %d obstacles",
		Current_level_num, N_s, Tunnel_exit_slice + 1, N_path, n_tun, Ring_d[N_s], Tunnel_reactor_slice, N_obstacles);
	return 1;
}

void tunnel_level_loaded(void)
{
	static int checked = 0, off = 0;
	Tunnel_ok = 0;
	if (!checked) {
		checked = 1;
		off = FindArg("-firstperson") || FindArg("-notunnel");
	}
	if (off || !Rails_enabled || (Game_mode & GM_MULTI) || Newdemo_state == ND_STATE_PLAYBACK)
		return;
	tunnel_build();
}
