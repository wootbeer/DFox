/*
 * DFox PC platform layer: presenting frames.
 *
 * The engine draws straight into the GL back buffer and calls
 * showRenderBuffer() when a frame is done. Like the DOS game it assumes the
 * previous frame is still there afterwards (menus and fades draw only what
 * changed, and read the screen back). Desktop GL doesn't promise that after
 * a swap, so the finished frame is copied to a texture before the swap and
 * painted back right after, exactly as the Android port does on GPUs that
 * refuse EGL_BUFFER_PRESERVED.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <SDL3/SDL.h>

#include "gr.h"
#include "platform.h"

extern const char *Document_path;

extern int can_save_screen;
extern void ogles_draw_saved_screen(GLuint saved_screen_tex);
extern void ogles_copy_screen_to_tex(GLenum format, int w, int h);

static GLuint Last_frame_tex = 0;
static GLint Last_frame_w = 0, Last_frame_h = 0;
static GLenum Last_frame_format = GL_RGB;

#ifdef __ANDROID__
#include <EGL/egl.h>
/* The engine (like DOS Descent) draws only what changes and expects the rest
 * of the screen to still be there after a frame is shown. The Descent-Android
 * port asked EGL to keep the frame (EGL_BUFFER_PRESERVED); do the same where
 * the GPU allows it, else copy the frame and put it back (save/restore_frame).
 * Checked every frame: the surface is recreated after the app is paused. */
static EGLSurface checked = EGL_NO_SURFACE;
int platform_resumed = 0;		/* set by input.c: back from the background */

static int frame_preserved(void)
{
	static int preserved = 0;
	EGLDisplay dpy = eglGetCurrentDisplay();
	EGLSurface surf = eglGetCurrentSurface(EGL_DRAW);
	if (surf == EGL_NO_SURFACE)
		return 0;
	if (surf != checked) {
		EGLint id = 0, n = 0, type = 0, behavior = 0;
		EGLint attribs[] = { EGL_CONFIG_ID, 0, EGL_NONE };
		EGLConfig config;
		checked = surf;
		preserved = 0;
		eglQueryContext(dpy, eglGetCurrentContext(), EGL_CONFIG_ID, &id);
		attribs[1] = id;
		if (eglChooseConfig(dpy, attribs, &config, 1, &n) && n == 1 &&
			eglGetConfigAttrib(dpy, config, EGL_SURFACE_TYPE, &type) &&
			(type & EGL_SWAP_BEHAVIOR_PRESERVED_BIT)) {
			eglSurfaceAttrib(dpy, surf, EGL_SWAP_BEHAVIOR, EGL_BUFFER_PRESERVED);
			preserved = eglQuerySurface(dpy, surf, EGL_SWAP_BEHAVIOR, &behavior) &&
				behavior == EGL_BUFFER_PRESERVED;
		}
		{
			EGLint r = 0, g = 0, b = 0, a = 0, d = 0;
			eglGetConfigAttrib(dpy, config, EGL_RED_SIZE, &r);
			eglGetConfigAttrib(dpy, config, EGL_GREEN_SIZE, &g);
			eglGetConfigAttrib(dpy, config, EGL_BLUE_SIZE, &b);
			eglGetConfigAttrib(dpy, config, EGL_ALPHA_SIZE, &a);
			eglGetConfigAttrib(dpy, config, EGL_DEPTH_SIZE, &d);
			platform_log("EGL config %d: rgba %d%d%d%d depth %d, frame kept by %s", (int) id,
				r, g, b, a, d, preserved ? "EGL (preserved swap)" : "copying it");
		}
	}
	return preserved;
}
#else
static int frame_preserved(void) { return 0; }
#endif

void diag_log(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	vfprintf(stderr, fmt, args);
	va_end(args);
	fputc('\n', stderr);
}

void getRenderBufferSize(GLint *width, GLint *height)
{
	int w = 0, h = 0;
	SDL_GetWindowSizeInPixels(platform_window, &w, &h);
	*width = w;
	*height = h;
}

static void save_frame(void)
{
	GLint w, h;
	getRenderBufferSize(&w, &h);
	if (w <= 0 || h <= 0)
		return;
	glEnable(GL_TEXTURE_2D);
	while (glGetError() != GL_NO_ERROR)
		;
	if (Last_frame_tex == 0 || w != Last_frame_w || h != Last_frame_h) {
		if (Last_frame_tex == 0)
			glGenTextures(1, &Last_frame_tex);
		glBindTexture(GL_TEXTURE_2D, Last_frame_tex);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		ogles_copy_screen_to_tex(Last_frame_format, w, h);	/* (power-of-two if it must be) */
		if (glGetError() != GL_NO_ERROR && Last_frame_format == GL_RGB) {
			/* some framebuffers can't be copied into an RGB texture */
			platform_log("frame copy: RGB refused, using RGBA");
			Last_frame_format = GL_RGBA;
			ogles_copy_screen_to_tex(Last_frame_format, w, h);
		}
		Last_frame_w = w;
		Last_frame_h = h;
	} else {
		glBindTexture(GL_TEXTURE_2D, Last_frame_tex);
		glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
	}
}

static void restore_frame(void)
{
	GLboolean depth, cull, blend;
	if (Last_frame_tex == 0)
		return;
	/* (not glIsEnabled: the Android emulator's GLES 1 library only handles
	 * client-array caps there and reads out of bounds for these) */
	glGetBooleanv(GL_DEPTH_TEST, &depth);
	glGetBooleanv(GL_CULL_FACE, &cull);
	glGetBooleanv(GL_BLEND, &blend);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	glDisable(GL_BLEND);
	glMatrixMode(GL_PROJECTION);
	glPushMatrix();
	glLoadIdentity();
	glMatrixMode(GL_MODELVIEW);
	glPushMatrix();
	glLoadIdentity();
	ogles_draw_saved_screen(Last_frame_tex);
	glPopMatrix();
	glMatrixMode(GL_PROJECTION);
	glPopMatrix();
	glMatrixMode(GL_MODELVIEW);
	if (depth) glEnable(GL_DEPTH_TEST);
	if (cull) glEnable(GL_CULL_FACE);
	if (blend) glEnable(GL_BLEND);
}

static void write_frame_bmp(const char *name)
{
	GLint w, h;
	SDL_Surface *s;
	getRenderBufferSize(&w, &h);
	s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_ABGR8888);
	if (!s)
		return;
	glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, s->pixels);
	SDL_FlipSurface(s, SDL_FLIP_VERTICAL);
	if (!SDL_SaveBMP(s, name))
		platform_log("screenshot %s failed: %s", name, SDL_GetError());
	SDL_DestroySurface(s);
}

/* Print Screen: pick the next free screenNN.bmp next to the exe. The frame is
 * read just before the next buffer swap, when the back buffer is complete. */
static char pending_shot[1100];
int platform_save_screenshot(char *name, int len)
{
	int i;
	for (i = 0; i < 1000; i++) {
		char path[1100];
		FILE *f;
		snprintf(path, sizeof(path), "%s/screen%03d.bmp", Document_path ? Document_path : ".", i);
		f = fopen(path, "rb");
		if (f) {
			fclose(f);
			continue;
		}
		snprintf(pending_shot, sizeof(pending_shot), "%s", path);
		snprintf(name, len, "screen%03d.bmp", i);
		return 1;
	}
	return 0;
}

/* Testing: DFOX_SCREENSHOT_EVERY=<n> writes frame n, 2n, ... as BMP;
 * DFOX_SHOT_SECS=<s> one shot every s seconds (shotNNNNN.bmp, by time);
 * DFOX_QUIT_SECS=<s> quits after s seconds. */
static void maybe_screenshot(void)
{
	static int frame = 0, every = -1;
	static double shot_secs = 0, quit_secs = 0, next_shot = 0;
	static Uint64 t0;
	double now;
	if (every < 0) {
		const char *e = SDL_getenv("DFOX_SCREENSHOT_EVERY");
		const char *ss = SDL_getenv("DFOX_SHOT_SECS");
		const char *q = SDL_getenv("DFOX_QUIT_SECS");
		every = e ? atoi(e) : 0;
		shot_secs = ss ? atof(ss) : 0;
		quit_secs = q ? atof(q) : 0;
		t0 = SDL_GetTicks();
		next_shot = shot_secs;
	}
	frame++;
	now = (SDL_GetTicks() - t0) / 1000.0;
	if (every > 0 && frame % every == 0) {
		char name[1100];
		snprintf(name, sizeof(name), "%s/shot%05d.bmp", Document_path ? Document_path : ".", frame);
		write_frame_bmp(name);
	}
	if (shot_secs > 0 && now >= next_shot) {
		char name[1100];
		snprintf(name, sizeof(name), "%s/shot%05d.bmp", Document_path ? Document_path : ".", (int)(now * 10));
		write_frame_bmp(name);
		next_shot += shot_secs;
	}
	if (quit_secs > 0 && now >= quit_secs) {
		platform_log("quitting after %.0f seconds (DFOX_QUIT_SECS)", now);
		_Exit(0);
	}
	if (pending_shot[0]) {
		write_frame_bmp(pending_shot);
		platform_log("screenshot saved: %s", pending_shot);
		pending_shot[0] = 0;
	}
}

void showRenderBuffer(void)
{
	static unsigned long frames = 0;
	if (frames++ == 0)
		platform_log("first frame shown");
	else if (frames == 600)
		platform_log("600 frames shown");
	maybe_screenshot();
	if (frame_preserved()) {
#ifdef __ANDROID__
		/* Menus draw only what changes. Keep a copy, for when the surface
		 * is replaced (the app was paused, the phone slept). */
		if (!platform_in_flight())
			save_frame();
#endif
		if (!SDL_GL_SwapWindow(platform_window)) {
			static int complaints = 0;
			if (complaints++ < 5)
				platform_log("swap failed: %s", SDL_GetError());
		}
	} else {
		save_frame();
		SDL_GL_SwapWindow(platform_window);
		restore_frame();
	}
	can_save_screen = !can_save_screen;
	input_end_frame();
	platform_pump_events();
#ifdef __ANDROID__
	/* Back from a pause on a new, empty surface: the frame is gone, and a
	 * menu waiting for input would stay black. The GL context is kept, so
	 * putting the last frame back is enough. (Descent-Android dropped its
	 * context and had menus redraw from scratch instead.) */
	{
		static EGLSurface last_surf = EGL_NO_SURFACE;
		EGLSurface surf = eglGetCurrentSurface(EGL_DRAW);
		if (surf != EGL_NO_SURFACE) {
			if ((last_surf != EGL_NO_SURFACE && surf != last_surf) || platform_resumed) {
				platform_log("new surface after a pause: redrawing");
				platform_resumed = 0;
				checked = EGL_NO_SURFACE;	/* (it may have the old one's handle) */
				restore_frame();
			}
			last_surf = surf;
		}
	}
#endif
}
