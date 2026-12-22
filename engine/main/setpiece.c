/*
 * DFox: set pieces. The robots a level already has along the track, given
 * ways in, Star Fox style (rails mode, tunnel levels).
 *
 * At level start the robots ahead are taken in groups (those close together
 * along the track) and each group is given a way in:
 *
 *   static    stays where the level put it, as before
 *   overtake  flies up from behind the camera, past the ship, into a V ahead
 *             of it, and keeps there for a while weaving and firing
 *   rush      appears far down the tunnel and closes in to that V
 *   sweep     appears at the far wall by its place and arcs across to it
 *   drop      appears at the ceiling over its place and drops to it
 *
 * A group that is not static is taken out of the level until the ship gets
 * near, then made again (same robot, shields, what it carries) at its way
 * in. "Appears" is the robot makers' materialising flash. Once a robot has
 * come in (and, in a V, kept with the ship for a while) its own AI takes
 * over again where it is; robots the ship leaves behind go as before
 * (rails.c). Every position is inside the free room the track measured, so
 * nothing is placed in a wall.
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
#include "robot.h"
#include "polyobj.h"
#include "ai.h"
#include "fireball.h"
#include "vclip.h"
#include "digi.h"
#include "args.h"

#include "rails.h"

extern void platform_log(const char *fmt, ...);

enum { P_STATIC, P_OVERTAKE, P_RUSH, P_SWEEP, P_DROP, N_PAT };
static const char *Pat_name[N_PAT] = { "static", "overtake", "rush", "sweep", "drop" };

#define MAX_GROUPS	80
#define MAX_IN_GROUP	5
#define MAX_ACTORS	64
#define GROUP_SPAN	35.0f		// robots this close along the track go together
#define START_CLEAR	140.0f		// robots this near the start stay as they are
#define V_LEAD		48.0f		// a V's point, ahead of the ship
#define ESCORT_TIME	4.5f		// seconds a V keeps with the ship
#define CAM_BEHIND	40.0f		// behind the camera (rails.c CAM_BACK 24, and some)

typedef struct {
	ubyte id;
	byte contains_type, contains_id, contains_count;
	ubyte behavior;
	fix shields;
	float s, fx, fy;		// its place: along the track, across (fractions of the room)
} staged;

typedef struct {
	char pat, n, done;
	float trigger;			// ship's distance along the track that sets it off
	staged r[MAX_IN_GROUP];
} sgroup;

typedef struct {
	short obj;
	int sig;
	char pat, j, n, done;
	float t;			// seconds since it came in
	float delay;			// waits this long first (a V comes in one by one)
	float s_home, fxh, fyh;		// where it ends up (sweep, drop)
	float fx0, fy0, l0;		// where it comes in from (lead or along the track)
	float fxf, fyf, lf;		// its place in the V
	float dur;			// coming in takes this long
} actor;

static sgroup G[MAX_GROUPS];
static int N_groups;
static actor A[MAX_ACTORS];
static int N_actors;
static short Act_of[MAX_OBJECTS];
static int Act_sig[MAX_OBJECTS];
static int On;
static int Log_on = -1;

static float smooth(float u)
{
	if (u <= 0) return 0;
	if (u >= 1) return 1;
	return u * u * (3 - 2 * u);
}

static float lerpf(float a, float b, float t) { return a + (b - a) * t; }

static float clampf(float x, float a, float b) { return x < a ? a : x > b ? b : x; }

// A place on the track: s along it, fx / fy across as a fraction of the free
// room there (-1..1, less a robot's radius).
static int track_place(float s, float fx, float fy, float rad, vms_vector *out, int *seg)
{
	vms_vector pos;
	vms_matrix m;
	fix ext[4];
	float ax, ay;
	rails_frame(fl2f(s), &pos, &m, seg, ext);
	fx = clampf(fx, -1, 1);
	fy = clampf(fy, -1, 1);
	ax = f2fl(ext[fx >= 0 ? 0 : 1]) - rad - 2.0f;
	ay = f2fl(ext[fy >= 0 ? 2 : 3]) - rad - 2.0f;
	if (ax < 0) ax = 0;
	if (ay < 0) ay = 0;
	vm_vec_scale_add2(&pos, &m.rvec, fl2f(fx * ax));
	vm_vec_scale_add2(&pos, &m.uvec, fl2f(fy * ay));
	*out = pos;
	return 1;
}

static void track_axes(float s, vms_matrix *m)
{
	vms_vector pos;
	int seg;
	rails_frame(fl2f(s), &pos, m, &seg, NULL);
}

// As a fraction of the free room there: the inverse of track_place.
static void to_fraction(float s, float x, float y, float rad, float *fx, float *fy)
{
	vms_vector pos;
	vms_matrix m;
	fix ext[4];
	int seg;
	float ax, ay;
	rails_frame(fl2f(s), &pos, &m, &seg, ext);
	ax = f2fl(ext[x >= 0 ? 0 : 1]) - rad - 2.0f;
	ay = f2fl(ext[y >= 0 ? 2 : 3]) - rad - 2.0f;
	*fx = ax > 1 ? clampf(x / ax, -0.95f, 0.95f) : 0;
	*fy = ay > 1 ? clampf(y / ay, -0.95f, 0.95f) : 0;
}

static unsigned hash(unsigned a, unsigned b)
{
	unsigned h = a * 2654435761u ^ (b + 0x9e3779b9u + (a << 6) + (a >> 2));
	h ^= h >> 15;
	h *= 2246822519u;
	h ^= h >> 13;
	return h;
}

int setpiece_scripted(int objnum)
{
	int a;
	if (!On || objnum < 0 || objnum >= MAX_OBJECTS)
		return 0;
	a = Act_of[objnum];
	return a >= 0 && Act_sig[objnum] == Objects[objnum].signature && !A[a].done;
}

void setpiece_init(void)
{
	static struct { short obj; float s, x, y; } c[MAX_OBJECTS];
	int n = 0, i, j, count[N_PAT];
	float ship_s, last_v = -1e9f, target_s = -1;
	int target = rails_target();

	N_groups = N_actors = 0;
	memset(Act_of, -1, sizeof(Act_of));
	memset(count, 0, sizeof(count));
	if (Log_on < 0)
		Log_on = getenv("DFOX_RAILS_LOG") ? 1 : 0;
	On = tunnel_active() && !FindArg("-nosetpieces") && !getenv("DFOX_NOSETPIECES");
	if (!On)
		return;
	ship_s = f2fl(rails_s());
	if (target >= 0) {
		fix s, x, y;
		if (rails_locate(&Objects[target].pos, Objects[target].segnum, &s, &x, &y))
			target_s = f2fl(s);
	}

	// the robots ahead, in order along the track
	for (i = 0; i <= Highest_object_index; i++) {
		object *o = &Objects[i];
		fix s, x, y;
		if (o->type != OBJ_ROBOT || i == target || Robot_info[o->id].boss_flag ||
			(o->flags & (OF_SHOULD_BE_DEAD | OF_EXPLODING)) || o->matcen_creator)
			continue;
		if (!rails_locate(&o->pos, o->segnum, &s, &x, &y))
			continue;
		if (f2fl(s) < ship_s + START_CLEAR || f2fl(s) > f2fl(rails_length()) - 20.0f)
			continue;
		c[n].obj = i;
		c[n].s = f2fl(s);
		c[n].x = f2fl(x);
		c[n].y = f2fl(y);
		n++;
	}
	for (i = 1; i < n; i++) {	// insertion sort by s
		int k = i;
		while (k > 0 && c[k - 1].s > c[k].s) {
			struct { short obj; float s, x, y; } t;
			memcpy(&t, &c[k], sizeof(t));
			memcpy(&c[k], &c[k - 1], sizeof(t));
			memcpy(&c[k - 1], &t, sizeof(t));
			k--;
		}
	}

	for (i = 0; i < n && N_groups < MAX_GROUPS;) {
		sgroup *g = &G[N_groups];
		int first = i, big = 0;
		unsigned h = hash(Current_level_num, N_groups);
		int u = h % 100;
		while (i < n && i - first < MAX_IN_GROUP && c[i].s - c[first].s < GROUP_SPAN) {
			if (Objects[c[i].obj].size > i2f(9))
				big = 1;
			i++;
		}
		memset(g, 0, sizeof(*g));
		g->n = i - first;
		if (g->n >= 2)
			g->pat = u < 45 ? P_OVERTAKE : u < 85 ? P_RUSH : P_SWEEP;
		else
			g->pat = u < 20 ? P_STATIC : u < 42 ? P_OVERTAKE : u < 60 ? P_RUSH : u < 80 ? P_SWEEP : P_DROP;
		// big ones (they'd fill the tunnel) come in from the side or stay
		if (big && (g->pat == P_OVERTAKE || g->pat == P_RUSH))
			g->pat = P_SWEEP;
		// a V keeps with the ship for a while: one at a time, and none
		// hanging about in front of the reactor
		if (g->pat == P_OVERTAKE || g->pat == P_RUSH) {
			float trig = c[first].s - (g->pat == P_OVERTAKE ? 200.0f : 230.0f);
			if (trig - last_v < 290.0f || (target_s > 0 && fabsf(c[first].s - target_s) < 140.0f))
				g->pat = g->n == 1 && ((h >> 8) & 1) ? P_DROP : P_SWEEP;
			else
				last_v = trig;
		}
		switch (g->pat) {
		case P_OVERTAKE: g->trigger = c[first].s - 200.0f; break;
		case P_RUSH:	 g->trigger = c[first].s - 230.0f; break;
		case P_SWEEP:	 g->trigger = c[first].s - 160.0f; break;
		default:	 g->trigger = c[first].s - 140.0f; break;
		}
		if (g->trigger < ship_s + 40.0f)
			g->trigger = ship_s + 40.0f;
		count[(int)g->pat]++;
		if (g->pat == P_STATIC) {
			N_groups++;
			continue;
		}
		for (j = 0; j < g->n; j++) {
			object *o = &Objects[c[first + j].obj];
			staged *st = &g->r[j];
			float rad = f2fl(o->size);
			st->id = o->id;
			st->contains_type = o->contains_type;
			st->contains_id = o->contains_id;
			st->contains_count = o->contains_count;
			st->behavior = o->ctype.ai_info.behavior;
			st->shields = o->shields;
			st->s = c[first + j].s;
			to_fraction(st->s, c[first + j].x, c[first + j].y, rad, &st->fx, &st->fy);
			// out of the level till its turn (no explosion, no score)
			o->flags |= OF_SHOULD_BE_DEAD;
		}
		N_groups++;
	}
	platform_log("setpiece: level %d: %d robots ahead in %d groups: %d static, %d overtake, %d rush, %d sweep, %d drop",
		Current_level_num, n, N_groups, count[P_STATIC], count[P_OVERTAKE], count[P_RUSH], count[P_SWEEP], count[P_DROP]);
}

static int make_robot(staged *st, vms_vector *pos, int seg)
{
	int objnum;
	object *o;
	ubyte behavior = st->behavior;
	objnum = obj_create(OBJ_ROBOT, st->id, seg, pos, &vmd_identity_matrix,
		Polygon_models[Robot_info[st->id].model_num].rad, CT_AI, MT_PHYSICS, RT_POLYOBJ);
	if (objnum < 0)
		return -1;
	o = &Objects[objnum];
	o->rtype.pobj_info.model_num = Robot_info[o->id].model_num;
	o->rtype.pobj_info.subobj_flags = 0;
	o->mtype.phys_info.mass = Robot_info[o->id].mass;
	o->mtype.phys_info.drag = Robot_info[o->id].drag;
	o->mtype.phys_info.flags |= PF_LEVELLING;
	o->shields = st->shields;
	o->contains_type = st->contains_type;
	o->contains_id = st->contains_id;
	o->contains_count = st->contains_count;
	// ways that need paths through the old mine: ordinary ones now
	if (behavior != AIB_STILL)
		behavior = AIB_NORMAL;
	init_ai_object(objnum, behavior, -1);
	Ai_local_info[objnum].player_awareness_type = PA_WEAPON_ROBOT_COLLISION;
	Ai_local_info[objnum].player_awareness_time = F1_0 * 3;
	return objnum;
}

// The materialising flash of the robot makers.
static void flash(int seg, vms_vector *pos, fix size)
{
	object_create_explosion(seg, pos, size, VCLIP_MORPHING_ROBOT);
	if (Vclip[VCLIP_MORPHING_ROBOT].sound_num > -1)
		digi_link_sound_to_pos(Vclip[VCLIP_MORPHING_ROBOT].sound_num, seg, 0, pos, 0, F1_0);
}

// Where an actor is meant to be, t seconds after it came in, with the ship
// at ship_s. Returns 0 once it has come in (its AI takes over).
static int actor_place(actor *a, float t, float ship_s, float rad, vms_vector *out, int *seg)
{
	float s, fx, fy;
	t -= a->delay;
	switch (a->pat) {
	case P_OVERTAKE:
	case P_RUSH:
		if (t < a->dur) {
			float u = t > 0 ? t / a->dur : 0, e = smooth(u);
			// overtaking: past the ship first, then into the V
			float e2 = a->pat == P_OVERTAKE ? smooth((u - 0.5f) / 0.5f) : e;
			s = ship_s + lerpf(a->l0, a->lf, e);
			fx = lerpf(a->fx0, a->fxf, e2);
			fy = lerpf(a->fy0, a->fyf, e2);
		} else if (t < a->dur + ESCORT_TIME) {
			float tau = t - a->dur, k = clampf(tau / 1.5f, 0, 1);
			s = ship_s + a->lf + k * 6.0f * sinf(0.8f * tau + a->j);
			fx = a->fxf + k * 0.3f * sinf(1.1f * tau + 1.7f * a->j);
			fy = a->fyf + k * 0.25f * sinf(1.6f * tau + 0.9f * a->j);
		} else
			return 0;
		break;
	case P_SWEEP:
		if (t >= a->dur)
			return 0;
		{
			float e = smooth(t > 0 ? t / a->dur : 0);
			s = a->s_home;
			fx = lerpf(a->fx0, a->fxh, e);
			fy = lerpf(a->fy0, a->fyh, e) + 0.3f * sinf(3.14159265f * e);
		}
		break;
	case P_DROP:
		if (t >= a->dur)
			return 0;
		{
			float u = t > 0 ? t / a->dur : 0, e = 1 - (1 - u) * (1 - u);
			s = a->s_home;
			fx = a->fxh;
			fy = lerpf(a->fy0, a->fyh, e);
		}
		break;
	default:
		return 0;
	}
	fx = clampf(fx, -1, 1);
	fy = clampf(fy, -1, 1);
	if (s > f2fl(rails_length()) - 5.0f)
		s = f2fl(rails_length()) - 5.0f;
	return track_place(s, fx, fy, rad, out, seg);
}

static void start_group(sgroup *g)
{
	int j;
	float ship_s = f2fl(rails_s());
	fix s, x, y;
	float ship_x = 0, ship_y = 0, cfx = 0.75f, cfy = 0.7f;
	if (ConsoleObject && rails_locate(&ConsoleObject->pos, ConsoleObject->segnum, &s, &x, &y)) {
		ship_x = f2fl(x);
		ship_y = f2fl(y);
	}
	if (g->pat == P_OVERTAKE) {
		// it flies past in the corner of the tunnel farthest from the ship:
		// if even that is too close, it comes from ahead instead
		vms_vector pos;
		vms_matrix m;
		fix ext[4];
		int ts, cx, cy;
		float rad = 0, best = -1, need;
		for (j = 0; j < g->n; j++) {
			float r = f2fl(Polygon_models[Robot_info[g->r[j].id].model_num].rad);
			if (r > rad)
				rad = r;
		}
		rails_frame(fl2f(ship_s), &pos, &m, &ts, ext);
		for (cx = -1; cx <= 1; cx += 2)
			for (cy = -1; cy <= 1; cy += 2) {
				float ax = f2fl(ext[cx > 0 ? 0 : 1]) - rad - 2.0f, ay = f2fl(ext[cy > 0 ? 2 : 3]) - rad - 2.0f;
				float dx, dy, d;
				if (ax < 0) ax = 0;
				if (ay < 0) ay = 0;
				dx = cx * ax - ship_x;
				dy = cy * ay - ship_y;
				d = sqrtf(dx * dx + dy * dy);
				if (d > best) {
					best = d;
					cfx = (float)cx;
					cfy = (float)cy;
				}
			}
		need = rad + (ConsoleObject ? f2fl(ConsoleObject->size) : 5.0f) + 3.0f;
		if (best < need)
			g->pat = P_RUSH;
	}
	for (j = 0; j < g->n && N_actors < MAX_ACTORS; j++) {
		staged *st = &g->r[j];
		actor *a = &A[N_actors];
		float dj = j - (g->n - 1) * 0.5f, half = (g->n - 1) * 0.5f + 0.5f;
		float rad = f2fl(Polygon_models[Robot_info[st->id].model_num].rad);
		vms_vector pos;
		int seg, objnum, k;
		memset(a, 0, sizeof(*a));
		a->pat = g->pat;
		a->j = j;
		a->n = g->n;
		a->s_home = st->s;
		a->fxh = st->fx;
		a->fyh = st->fy;
		// the V: its point nearest the ship
		a->lf = V_LEAD + fabsf(dj) * 12.0f;
		a->fxf = g->n > 1 ? dj / half * 0.6f : 0;
		a->fyf = 0.25f - fabsf(dj) * 0.12f;
		switch (g->pat) {
		case P_OVERTAKE:
			// behind the camera, on the side away from the ship
			a->l0 = -CAM_BEHIND - fabsf(dj) * 6.0f;
			a->fx0 = cfx;
			a->fy0 = cfy;
			a->dur = 2.0f;
			a->delay = j * 0.3f;
			break;
		case P_RUSH:
			a->l0 = 230.0f + fabsf(dj) * 12.0f;
			a->fx0 = dj / half * 0.4f;
			a->fy0 = (j & 1) ? 0.4f : -0.3f;
			a->dur = 2.6f;
			a->delay = j * 0.2f;
			break;
		case P_SWEEP:
			k = (st->fx > 0.15f) ? -1 : (st->fx < -0.15f) ? 1 : ((hash(Current_level_num, (unsigned)(st->s)) & 1) ? 1 : -1);
			a->fx0 = 0.85f * k;
			a->fy0 = 0.6f;
			a->dur = 2.4f;
			a->delay = j * 0.35f;
			break;
		case P_DROP:
			a->fy0 = 0.85f;
			a->dur = 1.3f;
			break;
		}
		if (!actor_place(a, 0, ship_s, rad, &pos, &seg))
			continue;
		seg = find_point_seg(&pos, seg);
		if (seg < 0) {
			// not in the tunnel after all: in the middle of the track there
			int ts;
			vms_matrix m;
			fix ext[4];
			float sp = a->pat == P_SWEEP || a->pat == P_DROP ? a->s_home : ship_s + a->l0;
			rails_frame(fl2f(sp), &pos, &m, &ts, ext);
			seg = find_point_seg(&pos, ts);
			if (seg < 0)
				continue;
		}
		objnum = make_robot(st, &pos, seg);
		if (objnum < 0)
			continue;
		{	// facing the ship, or the way it flies when it overtakes
			vms_matrix m;
			vms_vector f;
			track_axes(ship_s, &m);
			f = m.fvec;
			if (g->pat != P_OVERTAKE)
				vm_vec_negate(&f);
			vm_vector_2_matrix(&Objects[objnum].orient, &f, &m.uvec, NULL);
		}
		if (g->pat != P_OVERTAKE)
			flash(seg, &pos, Objects[objnum].size * 2);
		a->obj = objnum;
		a->sig = Objects[objnum].signature;
		Act_of[objnum] = N_actors;
		Act_sig[objnum] = a->sig;
		N_actors++;
	}
	if (Log_on)
		platform_log("setpiece: %s of %d at s=%.0f (t=%.1f)", Pat_name[(int)g->pat], g->n, ship_s, f2fl(GameTime));
}

void setpiece_frame(void)
{
	int i;
	float ship_s;
	if (!On)
		return;
	ship_s = f2fl(rails_s());
	for (i = 0; i < N_groups; i++)
		if (!G[i].done && G[i].pat != P_STATIC && ship_s >= G[i].trigger) {
			G[i].done = 1;
			// free the table of actors that are done
			if (N_actors > MAX_ACTORS - MAX_IN_GROUP) {
				int k, m = 0;
				for (k = 0; k < N_actors; k++)
					if (!A[k].done && Objects[A[k].obj].signature == A[k].sig) {
						A[m] = A[k];
						Act_of[A[m].obj] = m;
						m++;
					}
				N_actors = m;
			}
			start_group(&G[i]);
		}
	for (i = 0; i < N_actors; i++)
		if (!A[i].done)
			A[i].t += f2fl(FrameTime);
}

// After the robot's own AI: steer one that is coming in.
void setpiece_move(object *obj)
{
	int i = obj - Objects, a_i, seg;
	actor *a;
	vms_vector want, v;
	float dt, ship_next;
	fix mag;
	if (!On || i < 0 || i >= MAX_OBJECTS)
		return;
	a_i = Act_of[i];
	if (a_i < 0 || Act_sig[i] != obj->signature)
		return;
	a = &A[a_i];
	if (a->done)
		return;
	dt = f2fl(FrameTime);
	if (dt <= 0)
		return;
	ship_next = f2fl(rails_s()) + f2fl(rails_speed()) * dt;
	if (!actor_place(a, a->t + dt, ship_next, f2fl(obj->size), &want, &seg)) {
		a->done = 1;
		return;
	}
	// there by the next step
	vm_vec_sub(&v, &want, &obj->pos);
	vm_vec_scale(&v, fl2f(1.0f / dt));
	mag = vm_vec_mag_quick(&v);
	if (mag > i2f(240))
		vm_vec_scale(&v, fixdiv(i2f(240), mag));
	obj->mtype.phys_info.velocity = v;
	if (a->pat == P_OVERTAKE && a->t - a->delay < a->dur * 0.7f) {
		// flying past: nose first, not looking back at the ship
		vms_matrix m;
		track_axes(ship_next, &m);
		vm_vector_2_matrix(&obj->orient, &m.fvec, &m.uvec, NULL);
		vm_vec_zero(&obj->mtype.phys_info.rotvel);
	}
}
