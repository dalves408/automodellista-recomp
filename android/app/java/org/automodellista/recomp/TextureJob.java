package org.automodellista.recomp;

import android.content.Context;
import android.os.Process;
import java.io.BufferedInputStream;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.Locale;
import java.util.Properties;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/* The settings menu's TEXTURES page (src/am_texjob.c): the Android hi-res texture pack looked at, or downloaded,
 * checked and unpacked, on a thread of its own while the game runs. What to download is pinned in the app
 * (assets/texture_pack.txt, written by tools/installer/build_android_pack.py): the address, the size and the SHA-256.
 * A stopped or broken download goes on from where it was. The pack is unpacked beside textures/ and only takes its place
 * once whole, so an interruption at any point leaves the game as it was. Reports the lines am_texjob.h lists. */
final class TextureJob {
    static native void nativeLine(String line);
    static native void nativeEnd(boolean ok);

    private static final int TRIES = 8;             /* connections in a row that bring nothing */
    private static volatile boolean sStop;
    private static boolean sRunning;

    private final Properties mPins = new Properties();
    private final File mRoot, mPack;
    private File mCache, mPart, mWhole;
    private long mBytes, mSaid;

    private static final class Stopped extends IOException { }
    private static final class Failed extends IOException { Failed(String why) { super(why); } }

    private TextureJob(Context c, String root) throws IOException {
        mRoot = new File(root);
        mPack = new File(mRoot, "textures");
        try (InputStream in = c.getAssets().open("texture_pack.txt")) { mPins.load(in); }
        mBytes = Long.parseLong(pin("bytes"));
        mCache = new File(mRoot, "SaveData/Downloads/" + pin("sha256"));
        mPart = new File(mCache, "texture.bin.part");
        mWhole = new File(mCache, "texture.bin");
    }

    /* what: 0 look, 1 install, -1 stop. false: it could not be started. */
    static synchronized boolean go(Context c, String root, int what) {
        if (what < 0) { sStop = true; return true; }
        if (sRunning) return false;
        final TextureJob job;
        try { job = new TextureJob(c, root); }
        catch (Exception e) {
            android.util.Log.w("automodellista", "texture pack: " + e);
            return false;
        }
        sStop = false;
        sRunning = true;
        new Thread(() -> {
            boolean ok = false;
            Process.setThreadPriority(5);           /* the game first */
            try {
                if (what == 1) job.install();
                job.state();
                if (what == 1) nativeLine("done");
                ok = true;
            } catch (Stopped e) {
                nativeLine("stopped");
            } catch (Failed e) {
                nativeLine("error " + e.getMessage());
            } catch (Throwable e) {
                android.util.Log.w("automodellista", "texture pack", e);
                nativeLine("error The texture pack could not be installed (" + e.getClass().getSimpleName() + ").");
            }
            synchronized (TextureJob.class) { sRunning = false; }
            nativeEnd(ok);
        }, "textures").start();
        return true;
    }

    private String pin(String key) throws IOException {
        String v = mPins.getProperty(key);
        if (v == null) throw new IOException("no pin " + key);
        return v;
    }

    private void progress(int permille, String text, boolean always) {
        long now = System.nanoTime();
        if (!always && now - mSaid < 250000000L) return;
        mSaid = now;
        nativeLine("progress " + permille + " " + text);
    }

    private void state() throws IOException {
        if (current(mPack)) { nativeLine("state current 0 " + pin("revision")); return; }
        nativeLine("state " + (older() ? "older " : "none ") + left() + " " + pin("revision"));
    }

    private long left() {
        if (mWhole.length() == mBytes) return 0;
        return mBytes - Math.min(mPart.length(), mBytes);
    }

    private static String hex(byte[] b) {
        StringBuilder s = new StringBuilder();
        for (byte x : b) s.append(String.format(Locale.ROOT, "%02x", x & 255));
        return s.toString();
    }

    private interface Told { void at(long done); }

    private static String sha256(File f, Told told) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            MessageDigest d = MessageDigest.getInstance("SHA-256");
            byte[] buf = new byte[1 << 18];
            long done = 0;
            for (int n; (n = in.read(buf)) > 0; ) {
                if (told != null && sStop) throw new Stopped();
                d.update(buf, 0, n);
                done += n;
                if (told != null) told.at(done);
            }
            return hex(d.digest());
        } catch (java.security.NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
    }

    /* Holds this pack: the pinned file list, and every file on it at its size. */
    private boolean current(File dir) throws IOException {
        File list = new File(dir, "manifest.txt");
        if (!list.isFile() || !sha256(list, null).equals(pin("manifest_sha256"))) return false;
        int n = 0;
        try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(list), StandardCharsets.UTF_8))) {
            for (String line; (line = r.readLine()) != null; n++) {     /* <sha256> <bytes> <path> */
                String[] p = line.split(" ", 3);
                if (p.length != 3 || new File(dir, p[2]).length() != Long.parseLong(p[1])) return false;
            }
        }
        return n == Integer.parseInt(pin("files"));
    }

    /* Holds an earlier pack of ours. */
    private boolean older() throws IOException {
        File list = new File(mPack, "manifest.txt");
        return list.isFile() && mPins.getProperty("older", "").contains(sha256(list, null));
    }

    private static void delete(File f) {
        File[] in = f.listFiles();
        if (in != null) for (File x : in) delete(x);
        f.delete();
    }

    private void install() throws IOException {
        progress(-1, "Looking at the textures folder...", true);
        File[] all = mRoot.listFiles();
        if (all != null) for (File f : all) if (f.getName().startsWith(".texture-stage")) delete(f);   /* one cut short */
        if (current(mPack)) return;
        long need = left() + Long.parseLong(pin("extracted_bytes")) + (64L << 20), free = mRoot.getUsableSpace();
        if (free < need)
            throw new Failed(String.format(Locale.ROOT, "Not enough free space: the texture pack needs about %.1f GB free "
                    + "(%.1f GB is free).", need / 1e9, free / 1e9));
        if (mWhole.length() != mBytes) download();
        check();
        File stage = new File(mRoot, ".texture-stage"), staged = new File(stage, "textures");
        try {
            unpack(staged);
            progress(985, "Putting the textures in place...", true);
            if (!current(staged)) throw new Failed("The unpacked texture pack failed its check.");
            File old = null;
            boolean ours = older();
            if (mPack.exists()) {
                for (int i = 1; (old = new File(mRoot, "textures.previous-" + i)).exists(); i++) ;
                if (!mPack.renameTo(old)) throw new Failed("The old textures folder could not be moved.");
            }
            if (!staged.renameTo(mPack)) {
                if (old != null) old.renameTo(mPack);
                throw new Failed("The texture pack could not be moved into place.");
            }
            if (old != null && ours) delete(old);       /* anything else is the player's own: kept */
        } finally {
            delete(stage);
        }
        delete(mCache);
    }

    private void download() throws IOException {
        if (!mCache.isDirectory() && !mCache.mkdirs()) throw new Failed("The app's folder could not be written to.");
        if (mPart.length() > mBytes) mPart.delete();
        String why = "";
        for (int tries = 0; mPart.length() < mBytes; ) {
            long had = mPart.length();
            if (tries >= TRIES) throw new Failed("The download did not come through (" + why + "). What came is kept: try again later.");
            try {
                fetch(had);
            } catch (Stopped | Failed e) {
                throw e;
            } catch (IOException e) {
                android.util.Log.w("automodellista", "texture pack: " + e);
                why = e instanceof java.net.UnknownHostException ? "no internet connection"
                    : e instanceof java.net.SocketTimeoutException ? "no answer" : "the connection was lost";
            }
            if (mPart.length() > had) tries = 0;
            if (mPart.length() >= mBytes) break;
            if (why.isEmpty()) why = "the connection was lost";
            tries++;
            progress((int) (mPart.length() * 700 / mBytes), "The connection was lost: trying again...", true);
            for (int i = 0; i < 10 * Math.min(tries, 5); i++) {
                if (sStop) throw new Stopped();
                try { Thread.sleep(200); } catch (InterruptedException e) { throw new Stopped(); }
            }
        }
        if (!mPart.renameTo(mWhole)) throw new Failed("The app's folder could not be written to.");
    }

    /* One connection: from byte `at` on, until the end or until it breaks. */
    private void fetch(long at) throws IOException {
        HttpURLConnection c = (HttpURLConnection) new URL(pin("url")).openConnection();
        try {
            c.setConnectTimeout(20000);
            c.setReadTimeout(20000);
            c.setRequestProperty("Accept-Encoding", "identity");
            if (at > 0) c.setRequestProperty("Range", "bytes=" + at + "-");
            int code = c.getResponseCode();
            if (code == 404 || code == 410) throw new Failed("The texture pack is not on the download page.");
            if (code == 200) at = 0;                    /* from the start: the server does not go on in the middle */
            else if (code != 206 || !String.valueOf(c.getHeaderField("Content-Range")).startsWith("bytes " + at + "-"))
                throw new IOException("HTTP " + code);
            try (InputStream in = c.getInputStream(); OutputStream out = new FileOutputStream(mPart, at > 0)) {
                byte[] buf = new byte[1 << 16];
                for (int n; at < mBytes && (n = in.read(buf, 0, (int) Math.min(buf.length, mBytes - at))) > 0; ) {
                    if (sStop) throw new Stopped();
                    try { out.write(buf, 0, n); }
                    catch (IOException e) { throw new Failed("The download could not be written (is the storage full?)."); }
                    at += n;
                    progress((int) (at * 700 / mBytes), String.format(Locale.ROOT, "Downloading the texture pack: %d of %d MB",
                            at / 1000000, (mBytes + 500000) / 1000000), false);
                }
            }
        } finally {
            c.disconnect();
        }
    }

    private void check() throws IOException {
        String got = sha256(mWhole, done -> progress(700 + (int) (done * 50 / mBytes), "Checking the download...", false));
        if (!got.equals(pin("sha256"))) {
            mWhole.delete();
            throw new Failed("The download was damaged and has been deleted. Try again.");
        }
    }

    private void unpack(File dest) throws IOException {
        long total = Long.parseLong(pin("extracted_bytes")), done = 0;
        String under = dest.getCanonicalPath() + File.separator;
        byte[] buf = new byte[1 << 16];
        if (!dest.mkdirs()) throw new Failed("The app's folder could not be written to.");
        try (ZipInputStream zip = new ZipInputStream(new BufferedInputStream(new FileInputStream(mWhole), 1 << 18))) {
            for (ZipEntry e; (e = zip.getNextEntry()) != null; ) {
                File f = new File(dest, e.getName());
                if (!f.getCanonicalPath().startsWith(under)) throw new Failed("The texture pack holds an unsafe file name.");
                if (e.isDirectory()) { f.mkdirs(); continue; }
                f.getParentFile().mkdirs();
                try (OutputStream out = new FileOutputStream(f)) {
                    for (int n; (n = zip.read(buf)) > 0; ) {
                        if (sStop) throw new Stopped();
                        try { out.write(buf, 0, n); }
                        catch (IOException x) { throw new Failed("A texture file could not be written (is the storage full?)."); }
                        done += n;
                        progress(750 + (int) (Math.min(done, total) * 230 / total),
                                "Unpacking the textures: " + Math.min(done * 100 / total, 100) + " %", false);
                    }
                }
            }
        }
    }
}
