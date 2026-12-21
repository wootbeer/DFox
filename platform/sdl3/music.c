/*
 * DFox PC platform layer: music.
 *
 * Descent's songs are HMP files. engine/main/hmp.c converts them to standard
 * MIDI (hmp2mid, from the d1x project). On Windows the MIDI file is played by
 * the built-in Windows synthesizer through MCI, which is close to how the
 * game sounded on a General MIDI card. On Android the MIDI file goes to the
 * system's own MIDI player (MediaPlayer, in DFoxActivity.java). Elsewhere
 * music is silent for now.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <SDL3/SDL.h>

#include "hmp.h"

extern const char *Document_path;
extern void hmp2mid(hmp_file *hmp, unsigned char **midbuf, unsigned int *midlen);

void hmp_init(void) {}

#ifdef _WIN32
/* Declared here rather than via <windows.h>, whose byte/WORD types clash
 * with Descent's own (types.h, pulled in by hmp.h). Link with winmm. */
__declspec(dllimport) unsigned int __stdcall mciSendStringA(const char *command,
	char *ret, unsigned int ret_len, void *callback_window);

/* MCI has no volume control (and the synthesizer's own volume would change
 * the sound effects' too), so the music volume is baked into the MIDI file:
 * note velocities and channel-volume controllers are scaled, and the song is
 * restarted where it was when the volume changes. */
static bool music_open = false, music_loop = false, music_paused = false;
static unsigned char *song = NULL;	/* unscaled MIDI */
static unsigned int song_len = 0;
static int music_volume = 64;		/* 0..127 */
static int applied_volume = -1;		/* volume baked into the open file */

static unsigned int read_var(const unsigned char *b, unsigned int len, unsigned int *i)
{
	unsigned int v = 0;
	while (*i < len) {
		unsigned char c = b[(*i)++];
		v = (v << 7) | (c & 0x7f);
		if (!(c & 0x80))
			break;
	}
	return v;
}

/* General MIDI synths turn both note velocity and channel volume into
 * loudness roughly as the square of the value, so scaling both by the
 * fourth root of the slider fraction makes loudness follow the slider
 * evenly (scaling them by the fraction itself left half volume at 1/16). */
static void scale_midi(unsigned char *b, unsigned int len, int volume)
{
	unsigned int pos, hl;
	double f = SDL_sqrt(SDL_sqrt(volume / 127.0));
	if (len < 14 || SDL_memcmp(b, "MThd", 4))
		return;
	hl = (b[4] << 24) | (b[5] << 16) | (b[6] << 8) | b[7];
	pos = 8 + hl;
	while (pos + 8 <= len) {
		unsigned int tl = (b[pos + 4] << 24) | (b[pos + 5] << 16) | (b[pos + 6] << 8) | b[pos + 7];
		unsigned int i = pos + 8, end = pos + 8 + tl;
		unsigned char status = 0;
		if (end > len)
			end = len;
		if (!SDL_memcmp(b + pos, "MTrk", 4)) {
			while (i < end) {
				read_var(b, end, &i);			/* delta time */
				if (i >= end)
					break;
				if (b[i] >= 0x80)
					status = b[i++];
				if (status == 0xff) {			/* meta */
					unsigned int l;
					i++;
					l = read_var(b, end, &i);
					i += l;
					status = 0;
				} else if (status == 0xf0 || status == 0xf7) {	/* sysex */
					unsigned int l = read_var(b, end, &i);
					i += l;
					status = 0;
				} else if (status >= 0x80) {
					int type = status & 0xf0;
					if (type == 0xc0 || type == 0xd0) {
						i += 1;
					} else {
						if (i + 1 >= end)
							break;
						if (type == 0x90 && b[i + 1] > 0) {
							int v = (int) (b[i + 1] * f + 0.5);
							b[i + 1] = (unsigned char) (v < 1 ? 1 : v);
						} else if (type == 0xb0 && b[i] == 7) {
							b[i + 1] = (unsigned char) (b[i + 1] * f + 0.5);
						}
						i += 2;
					}
				} else {
					break;	/* malformed: leave the rest alone */
				}
			}
		}
		pos += 8 + tl;
	}
}

/* (Re)open the song with the current volume and play it from 'from_ms'. */
static int open_song(unsigned int from_ms)
{
	char path[1024], cmd[1200];
	unsigned char *buf;
	FILE *f;

	if (music_open) {
		mciSendStringA("stop dfoxmusic", NULL, 0, NULL);
		mciSendStringA("close dfoxmusic", NULL, 0, NULL);
		music_open = false;
	}
	if (!song)
		return -1;
	buf = malloc(song_len);
	if (!buf)
		return -1;
	SDL_memcpy(buf, song, song_len);
	scale_midi(buf, song_len, music_volume);
	snprintf(path, sizeof(path), "%s\\dfox-music.mid", Document_path ? Document_path : ".");
	f = fopen(path, "wb");
	if (!f) {
		free(buf);
		return -1;
	}
	fwrite(buf, 1, song_len, f);
	fclose(f);
	free(buf);

	snprintf(cmd, sizeof(cmd), "open \"%s\" type sequencer alias dfoxmusic", path);
	if (mciSendStringA(cmd, NULL, 0, NULL) != 0)
		return -1;
	mciSendStringA("set dfoxmusic time format milliseconds", NULL, 0, NULL);
	music_open = true;
	applied_volume = music_volume;
	music_paused = false;
	snprintf(cmd, sizeof(cmd), "play dfoxmusic from %u", from_ms);
	mciSendStringA(cmd, NULL, 0, NULL);
	return 0;
}

/* Called from the game thread (platform_pump_events) about once a second:
 * a looping song that is no longer playing starts again. MCI's sequencer
 * doesn't always report "stopped" at the end (it can sit at the end in
 * another mode), so anything but "playing" counts; near the end it
 * restarts from the top, otherwise it carries on where it is. */
void platform_music_poll(void)
{
	static Uint64 last;
	char mode[32] = "", pos[32] = "", len[32] = "";
	unsigned long p, l;
	Uint64 now = SDL_GetTicks();

	if (now - last < 1000)
		return;
	last = now;
	if (!music_open || !music_loop || music_paused)
		return;
	if (mciSendStringA("status dfoxmusic mode", mode, sizeof(mode), NULL) != 0)
		return;
	if (!SDL_strcmp(mode, "playing") || !SDL_strcmp(mode, "seeking"))
		return;
	mciSendStringA("status dfoxmusic position", pos, sizeof(pos), NULL);
	mciSendStringA("status dfoxmusic length", len, sizeof(len), NULL);
	p = strtoul(pos, NULL, 10);
	l = strtoul(len, NULL, 10);
	if (l == 0 || p + 1500 >= l)
		mciSendStringA("play dfoxmusic from 0", NULL, 0, NULL);
	else
		mciSendStringA("play dfoxmusic", NULL, 0, NULL);
}

void hmp_stop(hmp_file *hmp)
{
	(void) hmp;
	if (music_open) {
		mciSendStringA("stop dfoxmusic", NULL, 0, NULL);
		mciSendStringA("close dfoxmusic", NULL, 0, NULL);
		music_open = false;
	}
}

/* Called on crashes and fatal errors so the music doesn't play on with no
 * game window (MCI plays from its own thread). */
void platform_music_kill(void)
{
	music_loop = false;
	mciSendStringA("close all", NULL, 0, NULL);
	music_open = false;
}

void hmp_setvolume(hmp_file *hmp, int volume)
{
	(void) hmp;
	if (volume < 0) volume = 0;
	if (volume > 127) volume = 127;
	music_volume = volume;
	if (!music_open)
		return;
	if (volume == 0) {			/* off, or the game is paused */
		if (!music_paused)
			mciSendStringA("pause dfoxmusic", NULL, 0, NULL);
		music_paused = true;
	} else if (volume == applied_volume) {
		if (music_paused)		/* "play" works on every device, "resume" not */
			mciSendStringA("play dfoxmusic", NULL, 0, NULL);
		music_paused = false;
	} else {				/* new volume: re-bake, carry on */
		char pos[32] = "";
		mciSendStringA("status dfoxmusic position", pos, sizeof(pos), NULL);
		open_song((unsigned int) strtoul(pos, NULL, 10));
	}
}

int hmp_play(hmp_file *hmp, bool loop)
{
	unsigned char *midbuf = NULL;
	unsigned int midlen = 0;

	hmp_stop(hmp);
	hmp2mid(hmp, &midbuf, &midlen);
	if (!midbuf)
		return -1;
	free(song);
	song = midbuf;
	song_len = midlen;
	music_loop = loop;
	if (music_volume <= 0) {		/* load it, start when turned up */
		if (open_song(0) == 0) {
			mciSendStringA("pause dfoxmusic", NULL, 0, NULL);
			music_paused = true;
		}
	} else if (open_song(0) != 0)
		return -1;
	return 0;
}

#elif defined(__ANDROID__)
#include <jni.h>

/* Calls one of DFoxActivity's static music methods. */
static void call_java(const char *name, const char *sig, ...)
{
	JNIEnv *env = (JNIEnv *) SDL_GetAndroidJNIEnv();
	jobject activity;
	jclass cls;
	jmethodID m;
	va_list ap;

	if (!env || !(activity = (jobject) SDL_GetAndroidActivity()))
		return;
	cls = (*env)->GetObjectClass(env, activity);
	m = (*env)->GetStaticMethodID(env, cls, name, sig);
	if (m) {
		va_start(ap, sig);
		(*env)->CallStaticVoidMethodV(env, cls, m, ap);
		va_end(ap);
	}
	if ((*env)->ExceptionCheck(env))
		(*env)->ExceptionClear(env);
	(*env)->DeleteLocalRef(env, cls);
	(*env)->DeleteLocalRef(env, activity);
}

static int music_volume = 64;		/* 0..127 */

void platform_music_poll(void) { }	/* MediaPlayer loops by itself */

void platform_music_kill(void)
{
	call_java("musicStop", "()V");
}

void hmp_stop(hmp_file *hmp)
{
	(void) hmp;
	call_java("musicStop", "()V");
}

/* Same curve as the Windows build (fourth root of the slider), so the
 * default setting isn't too quiet. */
void hmp_setvolume(hmp_file *hmp, int volume)
{
	(void) hmp;
	if (volume < 0) volume = 0;
	if (volume > 127) volume = 127;
	music_volume = volume;
	call_java("musicVolume", "(F)V", (jdouble) SDL_sqrtf(SDL_sqrtf(volume / 127.0f)));
}

int hmp_play(hmp_file *hmp, bool loop)
{
	unsigned char *midbuf = NULL;
	unsigned int midlen = 0;
	char path[1024];
	FILE *f;
	JNIEnv *env;
	jstring jpath;

	hmp2mid(hmp, &midbuf, &midlen);
	if (!midbuf)
		return -1;
	snprintf(path, sizeof(path), "%s/dfox-music.mid", Document_path ? Document_path : ".");
	f = fopen(path, "wb");
	if (!f) {
		free(midbuf);
		return -1;
	}
	fwrite(midbuf, 1, midlen, f);
	fclose(f);
	free(midbuf);

	env = (JNIEnv *) SDL_GetAndroidJNIEnv();
	if (!env)
		return -1;
	jpath = (*env)->NewStringUTF(env, path);
	call_java("musicPlay", "(Ljava/lang/String;ZF)V", jpath, (jboolean) loop,
		(jdouble) SDL_sqrtf(SDL_sqrtf(music_volume / 127.0f)));
	(*env)->DeleteLocalRef(env, jpath);
	return 0;
}

#else   /* no system MIDI synthesizer: silent for now */

void platform_music_kill(void) { }
void platform_music_poll(void) { }
void hmp_stop(hmp_file *hmp) { (void) hmp; }
void hmp_setvolume(hmp_file *hmp, int volume) { (void) hmp; (void) volume; }
int hmp_play(hmp_file *hmp, bool loop) { (void) hmp; (void) loop; return 0; }

#endif
