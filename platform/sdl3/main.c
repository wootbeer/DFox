/*
 * DFox PC platform layer: entry point.
 *
 * Finds the game data, opens an SDL3 window with an OpenGL context (the
 * engine's renderer is OpenGL ES 1 style fixed-function GL, which desktop
 * OpenGL runs as-is), then hands over to the original descent_main().
 *
 * Options (besides Descent's own command line switches):
 *   -data <dir>      folder holding DESCENT.HOG and DESCENT.PIG
 *   -width <w> -height <h>   game resolution (default 1280x960)
 *   -fullscreen      borderless fullscreen at the desktop resolution
 *   -novsync         don't wait for vertical sync
 *   -nomouseflight   first person: mouse doesn't steer the ship
 *   -firstperson     original first-person game (see engine/main/rails.c)
 */
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <OpenGLES/ES1/gl.h>	/* GLES 1 on Android, desktop GL on PC */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>
#include <stdarg.h>

#include "platform.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#ifdef __ANDROID__
#include <android/log.h>
#endif

extern int descent_main(int argc, char **argv);
extern const char *Resource_path;
extern const char *Document_path;

SDL_Window *platform_window;
int platform_game_w = 1280, platform_game_h = 960;
int platform_mouse_flight = 1;
volatile int platform_quit_requested = 0;

/* Fatal errors: the console window closes with the game, so show them. */
/* Set when the player quits normally, or when the reason for quitting was
 * already shown; any other exit gets a message box (DOS-era checks in the
 * engine just print and exit). */
static int exit_explained = 0;

#if defined(__linux__) && !defined(__ANDROID__)
#include <execinfo.h>
extern char __executable_start;	/* where the binary is loaded (GNU ld) */
/* testing: DFOX_BACKTRACE=1 logs where a fatal error came from, as offsets
   into the binary (addr2line -f -e dfox <offset>) */
static void log_backtrace(void)
{
	void *pc[40];
	int n = backtrace(pc, 40), i;
	for (i = 0; i < n; i++)
		platform_log("  at 0x%lx", (unsigned long)((char *)pc[i] - &__executable_start));
}
#include <signal.h>
static void on_crash(int sig)
{
	platform_log("FATAL: signal %d", sig);
	log_backtrace();
	signal(sig, SIG_DFL);
	raise(sig);
}
static void install_backtrace(void)
{
	if (getenv("DFOX_BACKTRACE")) {
		signal(SIGSEGV, on_crash);
		signal(SIGABRT, on_crash);
		signal(SIGFPE, on_crash);
	}
}
#else
static void log_backtrace(void) {}
static void install_backtrace(void) {}
#endif

void platform_fatal(const char *msg)
{
	platform_log("FATAL: %s", msg);
	if (getenv("DFOX_BACKTRACE"))
		log_backtrace();
	exit_explained = 1;
	platform_music_kill();
	if (platform_window)
		SDL_HideWindow(platform_window);	/* a fullscreen window would cover the box */
	SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "DFox", msg, NULL);
}

static void fail(const char *what)
{
	char msg[512];
	snprintf(msg, sizeof(msg), "%s:\n%s", what, SDL_GetError());
	platform_fatal(msg);
}

static char *strip_slash(char *s);

/* Everything the game prints goes to dfox.log next to the exe (the Windows
 * build has no console). Crashes, fatal errors and exits are logged too. */
static char game_dir[1024] = ".";
static FILE *log_file = NULL;

void platform_log(const char *fmt, ...)
{
	va_list ap;
	FILE *f = log_file ? log_file : stderr;
	va_start(ap, fmt);
	vfprintf(f, fmt, ap);
	va_end(ap);
#ifdef __ANDROID__
	va_start(ap, fmt);
	__android_log_vprint(ANDROID_LOG_INFO, "DFox", fmt, ap);	/* adb logcat -s DFox */
	va_end(ap);
#endif
	fputc('\n', f);
	fflush(f);
}

static void open_log(void)
{
	char path[1100];
#ifdef __ANDROID__
	/* The app's own storage: the setup screen copies the game files there,
	 * and pilots, saves, descent.cfg and the log live beside them. */
	const char *base = SDL_GetAndroidInternalStoragePath();
#else
	const char *base = SDL_GetBasePath();
#endif

	if (base && *base) {
		snprintf(game_dir, sizeof(game_dir), "%s", base);
		strip_slash(game_dir);
	}
	snprintf(path, sizeof(path), "%s/dfox.log", game_dir);
	/* Route stdout/stderr (the engine's own messages) into the log. */
	/* Start a fresh log, then open it twice in append mode so both
	 * streams write at the end instead of over each other. */
	{
		FILE *f = fopen(path, "w");
		if (f)
			fclose(f);
	}
	if (freopen(path, "a", stderr)) {
		log_file = stderr;
		setvbuf(stderr, NULL, _IONBF, 0);
		if (freopen(path, "a", stdout))
			setvbuf(stdout, NULL, _IONBF, 0);
	}
}

void platform_clean_exit(void)
{
	exit_explained = 1;
}

static void log_exit(void)
{
	platform_log("exit");
	platform_music_kill();
	if (!exit_explained) {
		if (platform_window)
			SDL_HideWindow(platform_window);
		char msg[1400];
		snprintf(msg, sizeof(msg), "DFox stopped unexpectedly.\n\n"
			"The reason should be at the end of\n%s/dfox.log", game_dir);
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "DFox", msg, NULL);
	}
}

#ifdef _WIN32
/* A crash would otherwise just close the window. Say where it happened
 * (the address maps to a function with nm -n on the same build) and keep a
 * copy in dfox.log / dfox-crash.txt. */
static void report_crash(EXCEPTION_POINTERS *ep, const char *how)
{
	static volatile LONG reported = 0;
	char msg[600], path[1100];
	unsigned long long addr = (unsigned long long) (uintptr_t) ep->ExceptionRecord->ExceptionAddress;
	unsigned long long base = (unsigned long long) (uintptr_t) GetModuleHandleA(NULL);
	unsigned long long info = ep->ExceptionRecord->NumberParameters >= 2 ?
		(unsigned long long) ep->ExceptionRecord->ExceptionInformation[1] : 0;
	FILE *f;

	if (InterlockedExchange(&reported, 1))
		return;
	exit_explained = 1;
	snprintf(msg, sizeof(msg),
		"DFox crashed (%s).\n\nException 0x%08lx at dfox.exe+0x%llx (address 0x%llx, data 0x%llx).\n\n"
		"Details are in dfox.log and dfox-crash.txt next to the game; please send them along.",
		how, (unsigned long) ep->ExceptionRecord->ExceptionCode, addr - base, addr, info);
	platform_log("%s", msg);
	snprintf(path, sizeof(path), "%s/dfox-crash.txt", game_dir);
	f = fopen(path, "w");
	if (f) {
		fprintf(f, "%s\n", msg);
		fclose(f);
	}
	/* Stop the music and get the (possibly fullscreen) game window out of
	 * the way, or the box ends up hidden behind it and the game can't be
	 * closed. Then make sure the process really ends. */
	platform_music_kill();
	if (platform_window) {
		HWND hwnd = (HWND) SDL_GetPointerProperty(SDL_GetWindowProperties(platform_window),
			SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
		if (hwnd)
			ShowWindow(hwnd, SW_HIDE);
	}
	ClipCursor(NULL);
	ShowCursor(TRUE);
	MessageBoxA(NULL, msg, "DFox", MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND | MB_SYSTEMMODAL);
	TerminateProcess(GetCurrentProcess(), 3);
}

static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep)
{
	report_crash(ep, "unhandled exception");
	return EXCEPTION_EXECUTE_HANDLER;
}

/* Stack overflows and some driver-thread crashes never reach the filter
 * above, so catch the fatal kinds as they happen. (Drivers sometimes raise
 * and handle their own access violations, so those only get logged.) */
static LONG WINAPI crash_vectored(EXCEPTION_POINTERS *ep)
{
	DWORD code = ep->ExceptionRecord->ExceptionCode;
	if (code == EXCEPTION_STACK_OVERFLOW) {
		report_crash(ep, "stack overflow");
		TerminateProcess(GetCurrentProcess(), 3);
	} else if (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_ILLEGAL_INSTRUCTION ||
			   code == EXCEPTION_INT_DIVIDE_BY_ZERO || code == EXCEPTION_PRIV_INSTRUCTION) {
		unsigned long long addr = (unsigned long long) (uintptr_t) ep->ExceptionRecord->ExceptionAddress;
		unsigned long long base = (unsigned long long) (uintptr_t) GetModuleHandleA(NULL);
		platform_log("exception 0x%08lx at dfox.exe+0x%llx (address 0x%llx)",
			(unsigned long) code, addr - base, addr);
	}
	return EXCEPTION_CONTINUE_SEARCH;
}

static void install_crash_handlers(void)
{
	ULONG guarantee = 64 * 1024;
	SetThreadStackGuarantee(&guarantee);	/* room to report a stack overflow */
	SetUnhandledExceptionFilter(crash_filter);
	AddVectoredExceptionHandler(0, crash_vectored);
}
#endif

static int has_file(const char *dir, const char *name)
{
	char path[1024];
	SDL_PathInfo info;
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	if (SDL_GetPathInfo(path, &info))
		return 1;
	/* Linux file names are case sensitive; the GOG/CD files are upper case
	 * but people often have them lower case. cfile_get_filehandle() copes. */
	{
		char lower[64];
		size_t i;
		for (i = 0; name[i] && i < sizeof(lower) - 1; i++)
			lower[i] = (char) tolower((unsigned char) name[i]);
		lower[i] = 0;
		snprintf(path, sizeof(path), "%s/%s", dir, lower);
		return SDL_GetPathInfo(path, &info);
	}
}

static char *strip_slash(char *s)
{
	size_t n = strlen(s);
	while (n > 1 && (s[n - 1] == '/' || s[n - 1] == '\\'))
		s[--n] = 0;
	return s;
}

static const char *find_data_dir(const char *arg)
{
	static char buf[1024];
	const char *base = SDL_GetBasePath();
	const char *candidates[5];
	int n = 0, i;

	if (arg)
		candidates[n++] = arg;
#ifdef __ANDROID__
	candidates[n++] = game_dir;
#endif
	candidates[n++] = ".";
	if (base) {
		candidates[n++] = base;
		snprintf(buf, sizeof(buf), "%sdata", base);
		candidates[n++] = buf;
	}
	for (i = 0; i < n; i++) {
		if (has_file(candidates[i], "DESCENT.HOG") && has_file(candidates[i], "DESCENT.PIG"))
			return strip_slash(SDL_strdup(candidates[i]));
	}
	return NULL;
}

/* GL state the engine expects to find already set (also after the context
 * is replaced on Android, see render.c). */
void platform_gl_defaults(void)
{
	int pw, ph;
	SDL_GetWindowSizeInPixels(platform_window, &pw, &ph);
	glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	glEnable(GL_CULL_FACE);
	glCullFace(GL_BACK);
	glViewport(0, 0, pw, ph);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

int main(int argc, char **argv)
{
	const char *data_arg = NULL;
	int fullscreen = 0, vsync = 1, i, n = 0;
	char ws[16], hs[16];
	char **args;
	SDL_GLContext gl;

	open_log();
#ifdef _WIN32
	install_crash_handlers();
#endif
	install_backtrace();
	atexit(log_exit);
	platform_log("DFox starting in %s", game_dir);
	for (i = 0; i < argc; i++)
		platform_log("  arg %d: %s", i, argv[i]);

	for (i = 1; i < argc; i++) {
		if (!SDL_strcasecmp(argv[i], "-data") && i + 1 < argc) data_arg = argv[++i];
		else if (!SDL_strcasecmp(argv[i], "-width") && i + 1 < argc) platform_game_w = atoi(argv[++i]);
		else if (!SDL_strcasecmp(argv[i], "-height") && i + 1 < argc) platform_game_h = atoi(argv[++i]);
		else if (!SDL_strcasecmp(argv[i], "-fullscreen")) fullscreen = 1;
		else if (!SDL_strcasecmp(argv[i], "-novsync")) vsync = 0;
		else if (!SDL_strcasecmp(argv[i], "-nomouseflight")) platform_mouse_flight = 0;
	}

#ifdef __ANDROID__
	fullscreen = 1;		/* whole screen, system bars hidden */
#endif
	if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
		fail("SDL_Init failed");
		return 1;
	}

	Resource_path = find_data_dir(data_arg);
	if (!Resource_path) {
		platform_log("FATAL: DESCENT.HOG / DESCENT.PIG not found");
		exit_explained = 1;
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "DFox",
			"Can't find DESCENT.HOG and DESCENT.PIG.\n\n"
			"Put them next to the game, in a 'data' folder beside it,\n"
			"or start the game with:  dfox -data <folder>", NULL);
		return 1;
	}
	/* Portable: pilots, saves, descent.cfg, high scores, the log and add-on
	 * missions all live next to the game, wherever the data is. */
	Document_path = game_dir;
	platform_log("data: %s", Resource_path);

	if (fullscreen) {
		const SDL_DisplayMode *dm = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
		if (dm) {
			platform_game_w = dm->w;
			platform_game_h = dm->h;
		}
	}

#ifdef __ANDROID__
	/* The engine draws with OpenGL ES 1.1 (as the Descent-Android port did). */
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 1);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
	SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
	SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");	/* Back = Esc */
	SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");	/* input.c turns touches into clicks */
	/* As the Descent-Android port: an opaque 8-bit RGB surface. With an alpha
	 * channel the screen copies the menus rely on can fail (white boxes). */
	SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
	SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
	SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
	SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
	SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 16);
#else
	SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
#endif
	SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
	platform_window = SDL_CreateWindow("DFox", platform_game_w, platform_game_h,
		SDL_WINDOW_OPENGL | (fullscreen ? SDL_WINDOW_FULLSCREEN | SDL_WINDOW_BORDERLESS : 0));
	if (!platform_window) {
		fail("Can't create the window");
		return 1;
	}
#ifdef __ANDROID__
	/* The surface starts with room left for the system bars and grows when
	 * they hide. Wait for that before starting GL: a surface resized under a
	 * running GL context has crashed the emulator, and the engine sets its
	 * viewport once. */
	{
		Uint64 until = SDL_GetTicks() + 3000;
		int pw = 0, ph = 0;
		while (SDL_GetTicks() < until) {
			SDL_PumpEvents();
			SDL_GetWindowSizeInPixels(platform_window, &pw, &ph);
			if (pw == platform_game_w && ph == platform_game_h)
				break;
			SDL_Delay(20);
		}
		platform_log("surface %dx%d", pw, ph);
	}
#endif
	gl = SDL_GL_CreateContext(platform_window);
	if (!gl) {
		fail("Can't start OpenGL (is the graphics driver installed?)");
		return 1;
	}
	SDL_GL_SetSwapInterval(vsync ? 1 : 0);
	platform_log("window %dx%d, OpenGL %s / %s / %s", platform_game_w, platform_game_h,
		(const char *) glGetString(GL_VERSION), (const char *) glGetString(GL_VENDOR),
		(const char *) glGetString(GL_RENDERER));
#ifdef __ANDROID__
	platform_log("GL extensions: %s", (const char *) glGetString(GL_EXTENSIONS));
	{	/* settle now whether textures need power-of-two sizes (gr.c) */
		extern int ogles_screen_tex_size(int w, int h, int *tw, int *th);
		int tw, th;
		GLint planes = 0;
		ogles_screen_tex_size(1, 1, &tw, &th);
		glGetIntegerv(GL_MAX_CLIP_PLANES, &planes);	/* the top-down cut uses 2 */
		platform_log("clip planes: %d", (int) planes);
	}
#endif
	/* GL state the engine expects to find already set: on Android it is set
	 * by DescentView.initEgl() in Java, not by the C code. Without blending,
	 * transparent pixels (around font glyphs, etc.) draw as solid white. */
	platform_gl_defaults();
	/* The engine's coordinates are game pixels: if the OS gave a different
	 * drawable size (HiDPI), render at the game size and let GL scale. */
	{
		int pw, ph;
		SDL_GetWindowSizeInPixels(platform_window, &pw, &ph);
		if (pw > 0 && ph > 0 && !fullscreen) {
			platform_game_w = pw;
			platform_game_h = ph;
		}
	}
	input_init();

	/* Pass the original command line through, plus the screen size. */
	args = (char **) SDL_calloc(argc + 5, sizeof(char *));
	args[n++] = argv[0];
	for (i = 1; i < argc; i++) {
		if ((!SDL_strcasecmp(argv[i], "-data") || !SDL_strcasecmp(argv[i], "-width") ||
			 !SDL_strcasecmp(argv[i], "-height")) && i + 1 < argc) { i++; continue; }
		args[n++] = argv[i];
	}
	snprintf(ws, sizeof(ws), "%d", platform_game_w);
	snprintf(hs, sizeof(hs), "%d", platform_game_h);
	args[n++] = "-width";  args[n++] = ws;
	args[n++] = "-height"; args[n++] = hs;

	platform_log("starting game at %dx%d", platform_game_w, platform_game_h);
	i = descent_main(n, args);
	platform_log("game returned %d", i);
	return i;
}
