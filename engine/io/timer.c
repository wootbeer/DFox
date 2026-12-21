#include "fix.h"

#ifdef DFOX_SDL3
/* DFox PC: SDL's clock (portable to Windows), and an event pump. The engine
 * never pumps window events itself (Android injected them from Java), but
 * every wait loop reads the timer, so pumping here keeps menus responsive. */
#include <SDL3/SDL.h>
extern void platform_pump_events(void);
static Uint64 start_ns;
static Uint64 last_pump_ns;

void timer_init() {
	start_ns = SDL_GetTicksNS();
}

void timer_close() {}
void timer_set_rate(int count_val) {}
void timer_set_function(void * function) {}

static fix elapsed_fix(void) {
	return (fix) (((SDL_GetTicksNS() - start_ns) * 65536) / SDL_NS_PER_SECOND);
}

fix timer_get_fixed_seconds() {
	Uint64 now = SDL_GetTicksNS();
	if (now - last_pump_ns > 4 * SDL_NS_PER_MS) {
		last_pump_ns = now;
		platform_pump_events();
	}
	return elapsed_fix();
}

/* Called from inside the key/mouse handlers: must not pump (re-entrancy). */
fix timer_get_fixed_secondsX() {
	return elapsed_fix();
}

fix timer_get_approx_seconds() {
	return timer_get_fixed_seconds();
}

long timer_get_usecs() {
	return (long) ((SDL_GetTicksNS() - start_ns) / 1000);
}

void timer_set_joyhandler(void(*joy_handler)()) {}

#else
#include <sys/time.h>

struct timeval start;

void timer_init() {
	gettimeofday(&start, 0);
}

void timer_close() {

}

void timer_set_rate(int count_val) {

}

void timer_set_function(void * function) {

}

fix timer_get_fixed_seconds() {
	struct timeval end;
	double elapsed_s;
	
	gettimeofday(&end, 0);
	elapsed_s = ((double)end.tv_sec + end.tv_usec * 1e-6f) - ((double)start.tv_sec + start.tv_usec * 1e-6f);
	return fl2f(elapsed_s);
}

fix timer_get_fixed_secondsX() {
	return timer_get_fixed_seconds();
}

fix timer_get_approx_seconds() {
	return timer_get_fixed_seconds();
}

long timer_get_usecs() {
	struct timeval end;
	
	gettimeofday(&end, 0);
	return (end.tv_sec * 1000000 + end.tv_usec) - (start.tv_sec * 1000000 + start.tv_usec);
}

void timer_set_joyhandler(void(*joy_handler)()) {

}
#endif
