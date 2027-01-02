package org.automodellista.recomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.ImageDecoder;
import android.net.Uri;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.widget.ImageView;
import android.widget.Toast;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

/* "Auto Modellista border" in the system's Share list: a picture from the gallery becomes a border (src/am_border.c).
 * Apps can no longer open each other's folders, so this stands in for the borders folder. */
public class BorderActivity extends Activity {
    private static final int LONGEST = 2560;       /* as large as the borders that come with the game */
    private Bitmap mPicture;

    /* The folder the game looks in: AM_ROOT, as am_android.c picks it. */
    static File folder(Context c) {
        File in = c.getFilesDir(), ext = c.getExternalFilesDir(null);
        boolean out = !new File(in, "game/default.xbe").exists() && ext != null && new File(ext, "game/default.xbe").exists();
        return new File(out ? ext : in, "borders");
    }

    /* The app's own borders and the README into that folder, those that are not there. */
    static void unpack(Context c) {
        try {
            File dir = folder(c);
            String[] names = c.getAssets().list("borders");
            if (names == null || !(dir.isDirectory() || dir.mkdirs())) return;
            for (String n : names) {
                File f = new File(dir, n), part = new File(dir, "." + n);
                if (f.exists()) continue;
                try (InputStream i = c.getAssets().open("borders/" + n); OutputStream o = new FileOutputStream(part)) {
                    byte[] b = new byte[65536];
                    for (int k; (k = i.read(b)) > 0; ) o.write(b, 0, k);
                }
                if (!part.renameTo(f)) part.delete();
            }
        } catch (IOException | RuntimeException e) {
            android.util.Log.w("automodellista", "borders: " + e);
        }
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        Intent i = getIntent();
        final Uri uri = Intent.ACTION_SEND.equals(i.getAction()) ? i.<Uri>getParcelableExtra(Intent.EXTRA_STREAM) : null;
        /* only what another app hands over: never a file of our own by its path */
        if (uri == null || !"content".equals(uri.getScheme())) { say("That picture could not be opened."); return; }
        new Thread(() -> {
            Bitmap b = null;
            String name = "border";
            try {
                b = ImageDecoder.decodeBitmap(ImageDecoder.createSource(getContentResolver(), uri), (d, info, s) -> {
                    int w = info.getSize().getWidth(), h = info.getSize().getHeight(), m = Math.max(w, h);
                    d.setAllocator(ImageDecoder.ALLOCATOR_SOFTWARE);
                    if (m > LONGEST) d.setTargetSize(Math.max(1, w * LONGEST / m), Math.max(1, h * LONGEST / m));
                });
                name = nameOf(uri);
            } catch (Exception | OutOfMemoryError e) {
                android.util.Log.w("automodellista", "border: " + e);
            }
            final Bitmap got = b;
            final String n = name;
            runOnUiThread(() -> { if (!isFinishing() && !isDestroyed()) ask(got, n); });
        }, "border").start();
    }

    private void say(String text) {
        Toast.makeText(this, text, Toast.LENGTH_LONG).show();
        finish();
    }

    private void ask(Bitmap b, final String name) {
        if (b == null) { say("That picture could not be opened."); return; }
        mPicture = b;
        ImageView v = new ImageView(this);
        v.setImageBitmap(b);
        v.setAdjustViewBounds(true);
        v.setMaxHeight(getResources().getDisplayMetrics().heightPixels / 3);
        new AlertDialog.Builder(this).setTitle("Use this picture as a border?").setView(v)
            .setPositiveButton("Add", (d, w) -> save(name))
            .setNegativeButton("Cancel", (d, w) -> finish())
            .setOnCancelListener(d -> finish()).show();
    }

    /* The picture's own name as the menu can show it. */
    private String nameOf(Uri uri) {
        String n = null;
        try (Cursor c = getContentResolver().query(uri, new String[] { OpenableColumns.DISPLAY_NAME }, null, null, null)) {
            if (c != null && c.moveToFirst()) n = c.getString(0);
        } catch (RuntimeException e) { }
        if (n == null) return "border";
        int dot = n.lastIndexOf('.');
        if (dot > 0) n = n.substring(0, dot);
        n = n.replaceAll("[^A-Za-z0-9 _-]", "").replaceAll("^[ _-]+", "").trim();
        if (n.length() > 40) n = n.substring(0, 40).trim();
        return n.isEmpty() || n.equalsIgnoreCase("off") ? "border" : n;
    }

    private static boolean taken(File dir, String n) {
        return new File(dir, n + ".png").exists() || new File(dir, n + ".jpg").exists() || new File(dir, n + ".jpeg").exists();
    }

    private void save(String name) {
        File dir = folder(this);
        String n = name;
        for (int k = 2; taken(dir, n); k++) n = name + "-" + k;
        boolean clear = mPicture.hasAlpha();
        File f = new File(dir, n + (clear ? ".png" : ".jpg")), part = new File(dir, ".new-border");
        boolean ok = false;
        try {
            if (dir.isDirectory() || dir.mkdirs()) {
                try (OutputStream o = new FileOutputStream(part)) {
                    ok = mPicture.compress(clear ? Bitmap.CompressFormat.PNG : Bitmap.CompressFormat.JPEG, 92, o);
                }
                ok = ok && part.renameTo(f);
            }
        } catch (IOException e) {
            android.util.Log.w("automodellista", "border: " + e);
        }
        if (!ok) part.delete();
        say(ok ? "Added \"" + n.replaceAll("_[0-9]{1,2}x[0-9]{1,2}$", "") + "\". Pick it in the game's settings, under borders." : "The picture could not be saved.");
    }
}
