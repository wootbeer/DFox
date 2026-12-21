package wootbeer.dfox;

import android.content.Context;
import android.graphics.PixelFormat;
import android.media.MediaPlayer;
import android.os.Build;
import android.os.Bundle;
import android.view.View;
import android.view.WindowManager;
import android.util.Log;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

/**
 * The game: SDL's activity running libmain.so (the same C code as the PC
 * build). The game files and everything it saves live in getFilesDir(),
 * where {@link SetupActivity} put DESCENT.HOG and DESCENT.PIG.
 *
 * Music: the engine turns Descent's songs into a .mid file and calls the
 * static methods below (platform/sdl3/music.c), which play it with
 * Android's own MIDI player.
 */
public class DFoxActivity extends SDLActivity {
	private static final String TAG = "DFox";
	private static final Object musicLock = new Object();
	private static MediaPlayer music;
	private static float musicVolume = 0.85f;
	private static boolean musicEnded;		// a song that doesn't loop has finished

	/* An opaque surface, as the Descent-Android port had: the compositor never
	 * shows what is behind it. */
	@Override
	protected SDLSurface createSDLSurface(Context context) {
		SDLSurface surface = super.createSDLSurface(context);
		surface.getHolder().setFormat(PixelFormat.OPAQUE);
		return surface;
	}

	@Override
	protected String[] getLibraries() {
		return new String[]{"SDL3", "main"};
	}

	/* Go full screen before the game's surface exists: hiding the bars later
	 * resizes a live GL surface, which crashed the emulator's GL. */
	@Override
	protected void onCreate(Bundle savedInstanceState) {
		getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN
			| WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
		if (Build.VERSION.SDK_INT >= 28) {
			getWindow().getAttributes().layoutInDisplayCutoutMode =
				WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
		}
		hideBars();
		super.onCreate(savedInstanceState);
	}

	@Override
	public void onWindowFocusChanged(boolean hasFocus) {
		super.onWindowFocusChanged(hasFocus);
		if (hasFocus) {
			hideBars();
		}
	}

	private void hideBars() {
		getWindow().getDecorView().setSystemUiVisibility(
			View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
			| View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
			| View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
	}

	@Override
	protected void onPause() {
		super.onPause();
		synchronized (musicLock) {
			if (music != null && music.isPlaying()) {
				music.pause();
			}
		}
	}

	@Override
	protected void onResume() {
		super.onResume();
		synchronized (musicLock) {
			if (music != null && musicVolume > 0 && !musicEnded) {
				music.start();
			}
		}
	}

	@Override
	protected void onDestroy() {
		musicStop();
		super.onDestroy();
	}

	// --- called from C (music.c) on the game thread ---

	public static void musicPlay(String path, boolean loop, float volume) {
		synchronized (musicLock) {
			stopLocked();
			musicVolume = volume;
			musicEnded = false;
			try {
				MediaPlayer p = new MediaPlayer();
				p.setOnCompletionListener(new MediaPlayer.OnCompletionListener() {
					@Override
					public void onCompletion(MediaPlayer mp) {
						synchronized (musicLock) {
							musicEnded = true;
						}
					}
				});
				p.setDataSource(path);
				p.setLooping(loop);
				p.setVolume(volume, volume);
				p.prepare();
				if (volume > 0) {
					p.start();
				}
				music = p;
			} catch (Exception e) {
				Log.w(TAG, "can't play " + path, e);
			}
		}
	}

	public static void musicStop() {
		synchronized (musicLock) {
			stopLocked();
		}
	}

	public static void musicVolume(float volume) {
		synchronized (musicLock) {
			musicVolume = volume;
			if (music == null) {
				return;
			}
			try {
				music.setVolume(volume, volume);
				if (volume <= 0 && music.isPlaying()) {
					music.pause();		// off, or the game is paused
				} else if (volume > 0 && !music.isPlaying() && !musicEnded) {
					music.start();
				}
			} catch (IllegalStateException e) {
				Log.w(TAG, "music volume", e);
			}
		}
	}

	private static void stopLocked() {
		if (music != null) {
			try {
				music.stop();
			} catch (IllegalStateException ignored) {
			}
			music.release();
			music = null;
		}
	}
}
