/*
 * DFox PC platform layer: POSIX functions the engine uses that Windows'
 * C runtime doesn't have.
 */
#ifdef _WIN32
#include <stddef.h>
#include <ctype.h>
#include <SDL3/SDL.h>

static Uint64 rand48_state = 0x1234ABCD330EULL;

void srand48(long seed)
{
	rand48_state = (((Uint64) (Uint32) seed) << 16) | 0x330E;
}

long lrand48(void)
{
	rand48_state = (rand48_state * 0x5DEECE66DULL + 0xB) & 0xFFFFFFFFFFFFULL;
	return (long) (rand48_state >> 17);
}

char *strcasestr(const char *haystack, const char *needle)
{
	size_t n = SDL_strlen(needle);
	if (n == 0)
		return (char *) haystack;
	for (; *haystack; haystack++) {
		if (SDL_strncasecmp(haystack, needle, n) == 0)
			return (char *) haystack;
	}
	return NULL;
}
#endif
