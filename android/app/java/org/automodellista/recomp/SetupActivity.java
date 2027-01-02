package org.automodellista.recomp;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import java.io.File;

/* The first screen: starts the game when its files are there, else asks for the player's disc image and copies them
 * out of it, each checked (src/android/am_import_jni.c). */
public class SetupActivity extends Activity {
    static { System.loadLibrary("amimport"); }
    static native int nativeImport(int fd, String dest);
    static native int nativeProgress();
    static native String nativeWhy();

    private static final int PICK = 1;
    private static volatile boolean sRunning;
    private static volatile int sResult = -1;      /* the last import's exit code */
    private TextView mText;
    private Button mPick;
    private ProgressBar mBar;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (haveGame()) { play(); return; }
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setGravity(Gravity.CENTER);
        box.setBackgroundColor(0xFF101418);
        int pad = dp(32);
        box.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("Auto Modellista Recomp");
        title.setTextColor(Color.WHITE);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 28);
        title.setGravity(Gravity.CENTER);
        box.addView(title);

        mText = new TextView(this);
        mText.setTextColor(0xFFC8D0D8);
        mText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 17);
        mText.setGravity(Gravity.CENTER);
        mText.setPadding(0, dp(16), 0, dp(24));
        box.addView(mText);

        mBar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        mBar.setMax(1000);
        box.addView(mBar, new LinearLayout.LayoutParams(dp(420), LinearLayout.LayoutParams.WRAP_CONTENT));

        mPick = new Button(this);
        mPick.setText("Choose disc image");
        mPick.setOnClickListener(v -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("*/*");
            startActivityForResult(i, PICK);
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(16);
        box.addView(mPick, lp);

        Button report = new Button(this);
        report.setText("Report a problem");
        report.setOnClickListener(v -> startActivity(new Intent(this, ReportActivity.class)));
        lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(8);
        box.addView(report, lp);
        setContentView(box);
        refresh();
        mPick.requestFocus();
    }

    private int dp(float v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics());
    }

    private File gameDir() { return new File(getFilesDir(), "game"); }

    private boolean haveGame() {
        if (sRunning) return false;
        if (new File(gameDir(), "default.xbe").exists()) return true;
        File e = getExternalFilesDir(null);
        return e != null && new File(e, "game/default.xbe").exists();
    }

    private void play() {
        startActivity(new Intent(this, GameActivity.class));
        finish();
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req != PICK || res != RESULT_OK || data == null || data.getData() == null || sRunning) return;
        final Uri uri = data.getData();
        final ParcelFileDescriptor fd;
        try { fd = getContentResolver().openFileDescriptor(uri, "r"); }
        catch (Exception e) { mText.setText("That file could not be opened."); return; }
        if (fd == null) { mText.setText("That file could not be opened."); return; }
        sRunning = true;
        sResult = -1;
        final String dest = gameDir().getAbsolutePath();
        new Thread(() -> {
            int rc;
            try { rc = nativeImport(fd.getFd(), dest); } catch (Throwable t) { rc = 6; }
            try { fd.close(); } catch (Exception e) { }
            sResult = rc;
            sRunning = false;
        }, "import").start();
        refresh();
    }

    private void refresh() {
        if (isFinishing() || isDestroyed()) return;
        if (sRunning) {
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            mPick.setVisibility(View.GONE);
            mBar.setVisibility(View.VISIBLE);
            int p = nativeProgress();
            mBar.setProgress(p);
            mText.setText("Copying and checking the game files: " + p / 10 + "%");
            mText.postDelayed(this::refresh, 250);
            return;
        }
        if (sResult == 0 && haveGame()) { play(); return; }
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        mBar.setVisibility(View.GONE);
        mPick.setVisibility(View.VISIBLE);
        String why = sResult > 0 ? nativeWhy() : "";
        mText.setText(sResult > 0 ? (why.isEmpty() ? "The game files could not be copied." : why)
                : "To play, choose your own Auto Modellista (USA, Xbox) disc image (.iso).\n"
                + "The game files are copied out of it once, about 1.5 GB.");
    }
}
