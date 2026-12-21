package wootbeer.dfox;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Bundle;
import android.provider.DocumentsContract;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

/**
 * First run: DFox needs DESCENT.HOG and DESCENT.PIG from the player's own copy
 * of Descent. Pick the folder they are in (the system folder picker) and
 * they are copied into the app; after that the game starts straight away.
 * The import itself is Descent GX's (DataImporter).
 */
public class SetupActivity extends Activity {
	private static final int PICK_FOLDER = 1;
	private static final String[] REQUIRED = {"DESCENT.HOG", "DESCENT.PIG"};

	private TextView status;
	private Button pick;

	static File dataDir(Activity a) {
		return a.getFilesDir();
	}

	static boolean haveData(Activity a) {
		for (String name : REQUIRED) {
			if (new File(dataDir(a), name).length() <= 0) {
				return false;
			}
		}
		return true;
	}

	@Override
	protected void onCreate(Bundle savedInstanceState) {
		super.onCreate(savedInstanceState);
		if (haveData(this)) {
			startGame();
			return;
		}
		showPicker(null);
	}

	private void startGame() {
		startActivity(new Intent(this, DFoxActivity.class));
		finish();
	}

	private void showPicker(String error) {
		int pad = dp(28);
		LinearLayout root = new LinearLayout(this);
		root.setOrientation(LinearLayout.VERTICAL);
		root.setGravity(Gravity.CENTER);
		root.setPadding(pad, pad, pad, pad);
		root.setBackgroundColor(Color.rgb(12, 12, 14));

		TextView title = new TextView(this);
		title.setText("DFox");
		title.setTextSize(40);
		title.setTypeface(Typeface.DEFAULT_BOLD);
		title.setTextColor(Color.rgb(220, 40, 30));
		title.setGravity(Gravity.CENTER);
		root.addView(title);

		TextView body = new TextView(this);
		body.setText("Descent's levels, top-down.\n\n"
				+ "DFox needs DESCENT.HOG and DESCENT.PIG from your own copy of Descent "
				+ "(GOG, Steam or the CD, version 1.4 or 1.5). Choose the folder they are in; "
				+ "they are copied into the app.");
		body.setTextSize(16);
		body.setTextColor(Color.rgb(210, 210, 210));
		body.setGravity(Gravity.CENTER);
		body.setPadding(0, dp(12), 0, dp(20));
		body.setMaxWidth(dp(560));
		root.addView(body);

		pick = new Button(this);
		pick.setText("Choose folder");
		pick.setOnClickListener(new View.OnClickListener() {
			@Override
			public void onClick(View v) {
				openFolderPicker();
			}
		});
		root.addView(pick);

		status = new TextView(this);
		status.setTextSize(14);
		status.setTextColor(error != null ? Color.rgb(255, 120, 100) : Color.rgb(160, 160, 160));
		status.setGravity(Gravity.CENTER);
		status.setPadding(0, dp(16), 0, 0);
		status.setText(error != null ? error : "");
		root.addView(status);

		setContentView(root);
		pick.requestFocus();		// gamepad / TV remote: A or OK presses it
	}

	private void openFolderPicker() {
		try {
			Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
			startActivityForResult(intent, PICK_FOLDER);
		} catch (ActivityNotFoundException e) {
			showPicker("This device has no folder picker.");
		}
	}

	@Override
	protected void onActivityResult(int requestCode, int resultCode, Intent data) {
		super.onActivityResult(requestCode, resultCode, data);
		if (requestCode != PICK_FOLDER || resultCode != RESULT_OK || data == null || data.getData() == null) {
			return;
		}
		final Uri tree = data.getData();
		pick.setEnabled(false);
		status.setTextColor(Color.rgb(160, 160, 160));
		status.setText("Looking for the game files...");
		new Thread(new Runnable() {
			@Override
			public void run() {
				final String error = importFrom(DataImporter.Source.fromTree(tree));
				runOnUiThread(new Runnable() {
					@Override
					public void run() {
						if (error == null && haveData(SetupActivity.this)) {
							startGame();
						} else {
							showPicker(error != null ? error : "The files weren't copied.");
						}
					}
				});
			}
		}).start();
	}

	/** Copies the required files from the folder (or a folder just inside it). Null: done. */
	private String importFrom(DataImporter.Source root) {
		List<DataImporter.Source> top = DataImporter.listChildren(this, root);
		if (DataImporter.findChild(top, REQUIRED[0], false) == null) {
			for (DataImporter.Source s : top) {
				if (s.isDir) {
					List<DataImporter.Source> inner = DataImporter.listChildren(this, s);
					if (DataImporter.findChild(inner, REQUIRED[0], false) != null) {
						top = inner;
						break;
					}
				}
			}
		}
		List<DataImporter.CopyJob> jobs = new ArrayList<DataImporter.CopyJob>();
		StringBuilder missing = new StringBuilder();
		for (String name : REQUIRED) {
			DataImporter.Source src = DataImporter.findChild(top, name, false);
			if (src == null) {
				if (missing.length() > 0) missing.append(" and ");
				missing.append(name);
			} else {
				jobs.add(new DataImporter.CopyJob(src, name));	// always upper case: the engine looks for that
			}
		}
		if (missing.length() > 0) {
			return "That folder has no " + missing + ". Choose the folder Descent is installed in.";
		}
		return DataImporter.copy(this, dataDir(this), jobs, new DataImporter.Progress() {
			@Override
			public void update(final String text, final long done, final long total) {
				runOnUiThread(new Runnable() {
					@Override
					public void run() {
						status.setText(total > 0 ? text + "  " + (done * 100 / total) + "%" : text);
					}
				});
			}
		});
	}

	private int dp(int v) {
		return Math.round(v * getResources().getDisplayMetrics().density);
	}
}
