package org.automodellista.recomp;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.ClipData;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.PowerManager;
import android.provider.MediaStore;
import android.util.TypedValue;
import android.view.Gravity;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.BufferedInputStream;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Arrays;
import java.util.Collections;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/* Report a problem: the settings menu's REPORT page, the first screen, and a long press on the app's icon (a game that
 * does not start has no menu). One ZIP in the device's Downloads: the newest 3 game logs, the app's lines in Android's
 * own log, why Android says the app ended (with its crash traces), the settings, and what device this is. Addresses are
 * masked; saves and the Xbox Live identity are never read. Nothing is sent from here: the player shares the file, or
 * attaches it to the GitHub page that opens. In a process of its own, so it works when the game cannot start. */
public class ReportActivity extends Activity {
    private static final int T_TITLE = 0, T_ABOUT = 1, T_SHARE = 2, T_GITHUB = 3, T_CLOSE = 4, T_WORKING = 5, T_SAVED = 6,
            T_ATTACH = 7, T_FAILED = 8, T_NO_APP = 9;
    /* English, for the first time it opens without the game having run; the menu's own words otherwise (saveText) */
    static final String[] TEXT = { "Report a problem",
        "Makes one ZIP file with the game's newest logs, crash details, your settings and what device this is. Your saves and "
        + "Xbox Live identity are not in it, and nothing is sent until you send it. Report right after the problem, and say what "
        + "happened and where in the game.",
        "Share the report", "Report on GitHub", "Close", "Making the report...", "Saved in Downloads:",
        "Attach this file to the GitHub page (it needs a free GitHub account).", "The report could not be saved.",
        "No app on this device can open that. The file is in Downloads." };
    private static final String PREFS = "report";
    private static final long MAX_ZIP = 9L << 20;               /* Discord takes 10 MB, GitHub 25 */
    private static final int TAIL = 256 << 10, MAX_TRACE = 2 << 20;

    private String[] mText = TEXT;
    private Button mShare, mGit;
    private TextView mStatus, mError;
    private Uri mUri;                           /* the report made by this page, once it is */
    private String mName;
    private boolean mWorking;

    /* GameActivity: the page's words in the menu's language, kept for when the page opens without the game */
    static void saveText(Context c, String[] t) {
        SharedPreferences.Editor e = c.getSharedPreferences(PREFS, MODE_PRIVATE).edit();
        for (int i = 0; i < t.length; i++) e.putString("t" + i, t[i]);
        e.apply();
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        mText = getIntent().getStringArrayExtra("text");
        if (mText == null || mText.length < TEXT.length) {
            SharedPreferences p = getSharedPreferences(PREFS, MODE_PRIVATE);
            mText = new String[TEXT.length];
            for (int i = 0; i < mText.length; i++) mText[i] = p.getString("t" + i, TEXT[i]);
        }
        mShare = button(mText[T_SHARE], () -> make(false));
        mGit = button(mText[T_GITHUB], () -> make(true));
        build(mText[T_TITLE], mText[T_ABOUT], mShare, mGit, button(mText[T_CLOSE], this::finish));
        mShare.requestFocus();
    }

    private int dp(float v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics());
    }

    private Button button(String text, Runnable r) {
        Button b = new Button(this);
        b.setText(text);
        b.setAllCaps(false);
        b.setOnClickListener(v -> r.run());
        return b;
    }

    private TextView text(LinearLayout col, String s, int sp, int color) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        t.setPadding(0, 0, 0, dp(10));
        col.addView(t);
        return t;
    }

    private void build(String title, String about, Button... buttons) {
        LinearLayout col = new LinearLayout(this), row = new LinearLayout(this);
        ScrollView s = new ScrollView(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(32), dp(20), dp(32), dp(20));
        text(col, title, 24, 0xFFFFFFFF);
        text(col, about, 16, 0xFFC8D0D8);
        for (Button b : buttons) row.addView(b, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1f));
        row.setGravity(Gravity.CENTER);
        row.setPadding(0, 0, 0, dp(12));
        col.addView(row);
        mError = text(col, "", 16, 0xFFFFB060);
        mStatus = text(col, "", 16, 0xFFFFFFFF);
        s.setBackgroundColor(0xFF101418);
        s.setFillViewport(true);
        s.addView(col);
        setContentView(s);
    }

    /* where the game's files and saves are (am_android_boot looks in the same order) */
    private File root() {
        File in = getFilesDir(), ext = getExternalFilesDir(null);
        return !new File(in, "game/default.xbe").isFile() && ext != null && new File(ext, "game/default.xbe").isFile() ? ext : in;
    }

    private void make(final boolean github) {
        if (mWorking) return;
        mError.setText("");
        if (mUri != null) { send(github); return; }
        mWorking = true;
        mStatus.setText(mText[T_WORKING]);
        new Thread(() -> {
            Uri u = null;
            try { u = save(); } catch (Exception e) { android.util.Log.w("automodellista", "report", e); }
            final Uri got = u;
            runOnUiThread(() -> {
                mWorking = false;
                if (isFinishing() || isDestroyed()) return;
                mUri = got;
                if (got == null) { mStatus.setText(""); mError.setText(mText[T_FAILED]); return; }
                mStatus.setText(mText[T_SAVED] + " " + mName);
                send(github);
            });
        }, "report").start();
    }

    private void send(boolean github) {
        Intent i;
        if (github) {
            mStatus.setText(mText[T_SAVED] + " " + mName + "\n" + mText[T_ATTACH]);
            i = new Intent(Intent.ACTION_VIEW, Uri.parse("https://github.com/dalves408/automodellista-recomp/issues/new?title="
                    + Uri.encode("Problem: ") + "&body=" + Uri.encode("**What happened?**\n\n\n"
                    + "**Where in the game?** (mode, course and car, or which menu)\n\n\n"
                    + "**Report:** attach " + mName + " from your Downloads here.\n\n---\n" + brief() + "\n")));
        } else {
            Intent s = new Intent(Intent.ACTION_SEND).setType("application/zip").putExtra(Intent.EXTRA_STREAM, mUri)
                    .putExtra(Intent.EXTRA_SUBJECT, "Auto Modellista Recomp: " + mName).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            s.setClipData(ClipData.newRawUri(mName, mUri));     /* the read right goes with the chooser */
            i = Intent.createChooser(s, mText[T_SHARE]);
        }
        try { startActivity(i); } catch (Exception e) { mError.setText(mText[T_NO_APP]); }
    }

    private String version() {
        try {
            android.content.pm.PackageInfo p = getPackageManager().getPackageInfo(getPackageName(), 0);
            return p.versionName + " (" + p.getLongVersionCode() + ")";
        } catch (Exception e) { return "?"; }
    }

    private String brief() {
        ActivityManager.MemoryInfo m = new ActivityManager.MemoryInfo();
        getSystemService(ActivityManager.class).getMemoryInfo(m);
        String soc = Build.VERSION.SDK_INT >= 31 ? Build.SOC_MANUFACTURER + " " + Build.SOC_MODEL : Build.HARDWARE;
        return "Game " + version() + " | Android " + Build.VERSION.RELEASE + " | " + Build.MANUFACTURER + " " + Build.MODEL
                + " | " + soc + " | " + String.format(Locale.ROOT, "%.1f GB", m.totalMem / 1073741824.0);
    }

    private String device(File install) {
        StringBuilder b = new StringBuilder(brief()).append('\n');
        ActivityManager.MemoryInfo m = new ActivityManager.MemoryInfo();
        getSystemService(ActivityManager.class).getMemoryInfo(m);
        b.append("board ").append(Build.BOARD).append(", hardware ").append(Build.HARDWARE).append(", device ").append(Build.DEVICE)
                .append("\nbuild ").append(Build.DISPLAY).append(", SDK ").append(Build.VERSION.SDK_INT).append(", security patch ")
                .append(Build.VERSION.SECURITY_PATCH).append("\nABIs ").append(Arrays.toString(Build.SUPPORTED_ABIS))
                .append(", kernel ").append(System.getProperty("os.version")).append("\nmemory free ").append(m.availMem >> 20)
                .append(" of ").append(m.totalMem >> 20).append(" MB, low ").append(m.lowMemory);
        b.append("\nstorage free ").append(install.getUsableSpace() >> 20).append(" MB");
        PowerManager p = getSystemService(PowerManager.class);
        b.append("\nbattery saver ").append(p.isPowerSaveMode()).append(", heat level ").append(p.getCurrentThermalStatus())
                .append(" (0 none ... 6 shutdown)");
        android.view.Display d = getWindowManager().getDefaultDisplay();
        if (d != null) {
            b.append("\ndisplay now ").append(d.getMode());
            for (android.view.Display.Mode x : d.getSupportedModes()) b.append("\n  ").append(x);
        }
        return b.append('\n').toString();
    }

    /* ---- the ZIP */
    private Uri save() throws IOException {
        File install = root(), tmp = new File(getCacheDir(), "report.zip");
        mName = "automodellista-report-" + new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT).format(new Date()) + ".zip";
        try {
            write(tmp, install, 3);
            if (tmp.length() > MAX_ZIP) write(tmp, install, 1);
            ContentValues v = new ContentValues();
            v.put(MediaStore.MediaColumns.DISPLAY_NAME, mName);
            v.put(MediaStore.MediaColumns.MIME_TYPE, "application/zip");
            v.put(MediaStore.MediaColumns.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS);
            v.put(MediaStore.MediaColumns.IS_PENDING, 1);
            Uri u = getContentResolver().insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, v);
            if (u == null) throw new IOException("no place in Downloads");
            try (InputStream in = new FileInputStream(tmp); OutputStream out = getContentResolver().openOutputStream(u)) {
                if (out == null) throw new IOException("Downloads");
                copy(in, out, Long.MAX_VALUE);
            } catch (IOException | RuntimeException e) {
                getContentResolver().delete(u, null, null);     /* never half a report */
                throw e;
            }
            v.clear();
            v.put(MediaStore.MediaColumns.IS_PENDING, 0);
            getContentResolver().update(u, v, null, null);
            return u;
        } finally {
            tmp.delete();
        }
    }

    private void write(File zip, File install, int logs) throws IOException {
        try (ZipOutputStream z = new ZipOutputStream(new java.io.BufferedOutputStream(new FileOutputStream(zip)))) {
            text(z, "device.txt", device(install));
            exits(z);
            settings(z, new File(install, "automodellista.ini"));
            File[] l = new File(install, "SaveData/logs").listFiles((d, n) -> n.startsWith("automodellista-") && n.endsWith(".log"));
            if (l != null) {
                Arrays.sort(l, Collections.reverseOrder());     /* the names are dates */
                for (int i = 0; i < l.length && i < logs; i++) log(z, l[i], 0);
            }
            system(z);                                          /* a start that never got to its own log */
        }
    }

    private static void text(ZipOutputStream z, String name, String s) throws IOException {
        z.putNextEntry(new ZipEntry(name));
        z.write(s.getBytes(StandardCharsets.UTF_8));
        z.closeEntry();
    }

    private static void copy(InputStream in, OutputStream out, long max) throws IOException {
        byte[] b = new byte[65536];
        for (int n; max > 0 && (n = in.read(b, 0, (int) Math.min(b.length, max))) > 0; max -= n) out.write(b, 0, n);
    }

    /* a log with its addresses masked; tail: only that many bytes of its end. ISO 8859-1 keeps every byte as it is */
    private static void log(ZipOutputStream z, File f, int tail) throws IOException {
        if (!f.isFile()) return;
        try (RandomAccessFile r = new RandomAccessFile(f, "r")) {
            if (tail > 0 && r.length() > tail) r.seek(r.length() - tail);
            BufferedReader in = new BufferedReader(new InputStreamReader(new BufferedInputStream(
                    new FileInputStream(r.getFD())), StandardCharsets.ISO_8859_1), 65536);
            z.putNextEntry(new ZipEntry(f.getName()));
            for (String s; (s = in.readLine()) != null; ) {
                int env = s.indexOf("env.txt: "), eq = env < 0 ? -1 : s.indexOf('=', env);
                if (eq > 0 && isPrivate(s.substring(env + 9, eq))) s = s.substring(0, eq + 1) + " (left out)";
                z.write((mask(s) + "\n").getBytes(StandardCharsets.ISO_8859_1));
            }
            z.closeEntry();
        }
    }

    /* this app's lines in Android's log (an app is shown no others), its end */
    private void system(ZipOutputStream z) {
        File f = new File(getCacheDir(), "android-log.txt");
        try {
            Process p = new ProcessBuilder("logcat", "-d", "-t", "3000", "-f", f.getPath()).redirectErrorStream(true).start();
            if (!p.waitFor(5, java.util.concurrent.TimeUnit.SECONDS)) p.destroyForcibly();
            log(z, f, TAIL);
        } catch (Exception e) {
            android.util.Log.w("automodellista", "logcat", e);
        } finally {
            f.delete();
        }
    }

    /* a.b.c.d -> a.b.x.x (not this device's own or everyone's), and a MAC keeps its maker's half */
    static String mask(String s) {
        StringBuilder b = null;
        int n = s.length(), from = 0;
        for (int i = 0; i < n; i++) {
            char c = s.charAt(i);
            if (Character.digit(c, 16) < 0 || i > 0 && (isWord(s.charAt(i - 1)) || s.charAt(i - 1) == '.')) continue;
            int end = mac(s, i);
            String to = null;
            if (end > 0) to = s.substring(i, i + 9) + "xx:xx:xx";
            else if (c >= '0' && c <= '9' && (end = ip(s, i)) > 0) {
                String a = s.substring(i, end);
                int dot = a.indexOf('.', a.indexOf('.') + 1);
                if (!a.startsWith("127.") && !a.startsWith("0.") && !a.startsWith("255.")) to = a.substring(0, dot) + ".x.x";
            }
            if (to == null) { if (end > 0) i = end - 1; continue; }
            if (b == null) b = new StringBuilder(n);
            b.append(s, from, i).append(to);
            from = end;
            i = end - 1;
        }
        return b == null ? s : b.append(s, from, n).toString();
    }
    private static boolean isWord(char c) { return c >= '0' && c <= '9' || c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z' || c == '_'; }
    private static int mac(String s, int i) {                   /* the end of a MAC address at i, 0 = none */
        if (i < 0 || i + 17 > s.length()) return 0;
        for (int k = 0; k < 17; k++)
            if (k % 3 == 2 ? s.charAt(i + k) != ':' && s.charAt(i + k) != '-' : Character.digit(s.charAt(i + k), 16) < 0) return 0;
        return i + 17 < s.length() && isWord(s.charAt(i + 17)) ? 0 : i + 17;
    }
    private static int ip(String s, int i) {                    /* the end of an IPv4 address at i, 0 = none */
        int n = s.length();
        for (int part = 0; part < 4; part++) {
            int v = 0, d = 0;
            while (i < n && d < 4 && s.charAt(i) >= '0' && s.charAt(i) <= '9') { v = v * 10 + s.charAt(i++) - '0'; d++; }
            if (d == 0 || d > 3 || v > 255) return 0;
            if (part < 3 && (i >= n || s.charAt(i++) != '.')) return 0;
        }
        return i < n && (isWord(s.charAt(i)) || s.charAt(i) == '.' && i + 1 < n && isWord(s.charAt(i + 1))) ? 0 : i;
    }

    private static boolean isPrivate(String key) {
        String k = key.toLowerCase(Locale.ROOT).replace("keyboard", "");
        for (String w : new String[] { "peer", "addr", "host", "server", "name", "ip", "user", "key" }) if (k.contains(w)) return true;
        return false;
    }

    private static void settings(ZipOutputStream z, File ini) throws IOException {
        if (!ini.isFile()) return;
        StringBuilder b = new StringBuilder();
        try (BufferedReader in = new BufferedReader(new InputStreamReader(new FileInputStream(ini), StandardCharsets.UTF_8))) {
            for (String s; (s = in.readLine()) != null; ) {
                int eq = s.indexOf('=');
                b.append(eq > 0 && isPrivate(s.substring(0, eq)) ? s.substring(0, eq) + "= (left out)" : mask(s)).append('\n');
            }
        }
        text(z, "settings-for-report.txt", b.toString());
    }

    /* why the app's last runs ended, from Android itself: killed for memory, not answering, crashed in the driver... */
    private void exits(ZipOutputStream z) throws IOException {
        List<ApplicationExitInfo> l;
        if (Build.VERSION.SDK_INT < 30) return;
        try { l = getSystemService(ActivityManager.class).getHistoricalProcessExitReasons(null, 0, 16); }
        catch (RuntimeException e) { return; }
        SimpleDateFormat f = new SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.ROOT);
        StringBuilder b = new StringBuilder("reasons: 1 closed itself, 2 signal, 3 low memory, 4 crash (Java), 5 crash (native), "
                + "6 not answering, 7 start failed, 9 resource use, 10 user asked, 11 user stopped, 13 other\n");
        int traces = 0;
        for (ApplicationExitInfo x : l) {
            b.append(f.format(new Date(x.getTimestamp()))).append(' ').append(x.getProcessName()).append(" reason ").append(x.getReason())
                    .append(" status ").append(x.getStatus()).append(" importance ").append(x.getImportance()).append(" memory ")
                    .append(x.getRss() >> 10).append(" MB");
            if (x.getDescription() != null) b.append(" | ").append(mask(x.getDescription()));
            if (traces < 3 && (x.getReason() == ApplicationExitInfo.REASON_CRASH_NATIVE || x.getReason() == ApplicationExitInfo.REASON_ANR)) {
                try (InputStream in = x.getTraceInputStream()) {
                    if (in != null) {
                        String name = "trace-" + ++traces + (x.getReason() == ApplicationExitInfo.REASON_ANR ? ".txt" : ".pb");
                        z.putNextEntry(new ZipEntry(name));
                        copy(in, z, MAX_TRACE);
                        z.closeEntry();
                        b.append(" | ").append(name);
                    }
                }
            }
            b.append('\n');
        }
        text(z, "exits.txt", b.toString());
    }
}
