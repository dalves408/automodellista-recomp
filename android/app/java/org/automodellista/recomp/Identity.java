package org.automodellista.recomp;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.security.GeneralSecurityException;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import javax.crypto.Cipher;
import javax.crypto.Mac;
import javax.crypto.spec.IvParameterSpec;
import javax.crypto.spec.SecretKeySpec;

/* A player's own Xbox console identity and Xbox Live (Insignia) account, put into this install: Setup Insignia
 * (tools/insignia_setup) for the Android app, after Halo 2's. The files are the ones that tool writes
 * (SaveData/Identity/{eeprom.bin, hddinfo.txt, eepromkey.bin, titlekeys.bin}, SaveData/DiskConfig.bin).
 *
 * The player hands over files in any order and by any name; each is known by its size and contents. Nothing is saved
 * until the identity is verified against real hardware: the console's own BIOS and MCPX boot ROM (or the key a PC
 * install kept from them) must open the EEPROM's sealed section, which only an EEPROM a real console wrote passes.
 * Nothing here goes on a network or into a log. No Android classes: scripts can test it on a PC. */
final class Identity {
    static final int NONE = 0, EEPROM = 1, EEPROM_BAD = 2, PROOF = 3, KEY = 4, ACCOUNTS = 5;     /* what add() took */
    private static final int XO_K1_VA = 0x00973E84, XO_K2_VA = 0x00973E70;     /* default.xbe (am_account.c) */
    private static final int SECTORS = 11, HDR = 0x0C;      /* drive sectors 9-19: machine account, 10, 11 directory, users */
    static final int MAX_FILE = 1 << 20;

    private final File mSave, mXbe, mDir, mDisk;
    private byte[] mEe, mKeyFile, mTitleFile, mBios, mMcpx, mHddKey, mAccounts;
    private byte[] mEeKey, mHd, mTitle;                     /* set by verify() */
    private boolean mSavedState;                            /* what is held came from this install */

    /* root: the app's folder with game/ and SaveData/ */
    Identity(File root) {
        mSave = new File(root, "SaveData");
        mXbe = new File(root, "game/default.xbe");
        mDir = new File(mSave, "Identity");
        mDisk = new File(mSave, "DiskConfig.bin");
        for (String n : new String[] { "eeprom.bin", "eepromkey.bin", "titlekeys.bin", "hddinfo.txt" }) {
            byte[] b = read(new File(mDir, n));
            if (b != null) add(b);
        }
        mSavedState = verify();
    }

    boolean hasEeprom() { return mEe != null; }
    boolean hasProof() { return mBios != null && mMcpx != null || mKeyFile != null; }
    boolean hasBios() { return mBios != null; }
    boolean hasMcpx() { return mMcpx != null; }
    boolean verified() { return mTitle != null; }
    boolean saved() { return mSavedState; }
    /* the file with the hard-drive key is another console's */
    boolean wrongKey() { return mHd != null && mHddKey != null && !MessageDigest.isEqual(mHd, mHddKey); }
    String serialEnd() {
        StringBuilder b = new StringBuilder();
        for (int i = 0x3C; i < 0x40; i++) b.append(mEe[i] >= 32 && mEe[i] < 127 ? (char) mEe[i] : '?');
        return b.toString();
    }

    /* ---- the files ---- */
    int add(byte[] b) {
        if (b.length == 256) {
            if (sum(b, 0x34, 0x60) != rd32(b, 0x30) || sum(b, 0x64, 0xC0) != rd32(b, 0x60)) return EEPROM_BAD;
            if (mEe != null && !Arrays.equals(mEe, b)) { mBios = mMcpx = mKeyFile = mTitleFile = mHddKey = mAccounts = null; }
            mEe = b;
            return EEPROM;
        }
        if (b.length == 16) { mKeyFile = b; return PROOF; }
        if (b.length == 288) { mTitleFile = b; return PROOF; }
        if (b.length == 512) { mMcpx = b; return PROOF; }
        if (b.length == 0x40000 || b.length == 0x80000 || b.length == 0x100000) { mBios = b; return PROOF; }
        if (b.length == 16 * 512) return accounts(Arrays.copyOfRange(b, 512, 512 + SECTORS * 512));     /* DiskConfig.bin: 8-23 */
        if (b.length < 0x10000) {       /* EvoX's or UnleashX's hddinfo.txt: "XboxHDKey", not the drive's lock password */
            String s = new String(b, java.nio.charset.StandardCharsets.ISO_8859_1);
            int at = s.indexOf("XboxHDKey");
            if (at < 0) return NONE;
            int end = s.indexOf('\n', at);
            byte[] k = hex(s.substring(at + 9, end < 0 ? s.length() : end));
            if (k == null) return NONE;
            mHddKey = k;
            return KEY;
        }
        return NONE;
    }

    /* a file too large for add(): a dump of the console's drive, raw or xemu's .qcow2 */
    int addDrive(FileChannel f) {
        byte[] s = new byte[SECTORS * 512];
        try {
            for (int i = 0; i < SECTORS; i++) System.arraycopy(sector(f, 9 + i), 0, s, i * 512, 512);
        } catch (IOException | RuntimeException e) { return NONE; }
        return accounts(s);
    }

    private int accounts(byte[] s) {
        int valid = 0;
        for (int i = 0; i < SECTORS; i++) {
            byte[] c = Arrays.copyOfRange(s, i * 512, i * 512 + 512);
            if (Arrays.equals(c, new byte[512])) continue;
            if (!sectorOk(c)) return NONE;
            valid++;
        }
        if (valid == 0) return NONE;
        mAccounts = s;
        return ACCOUNTS;
    }

    /* ---- the proof ---- */
    /* a second or two with a BIOS: off the screen's thread */
    boolean verify() {
        mEeKey = mHd = mTitle = null;
        if (mEe == null) return false;
        if (mBios != null && mMcpx != null) {
            byte[] flash = Arrays.copyOfRange(mBios, mBios.length - 0x40000, mBios.length);
            byte[] k = Arrays.copyOfRange(mMcpx, 0x19C, 0x1AC), in = new byte[48];
            for (int i = 0; i < 16; i++) { in[i] = k[i]; in[16 + i] = flash[0x3FDF0 + i]; in[32 + i] = (byte) (k[i] ^ 0x5C); }
            byte[] cert = search(rc4(sha1(in), flash, 0x39E00, 0x3D400));
            if (cert == null) cert = search(rc4(Arrays.copyOfRange(mMcpx, 0x1A5, 0x1B5), flash, 0x39E00, 0x3FE00));
            if (cert != null) mTitle = titleKeys(cert);
        }
        if (mTitle == null && mKeyFile != null && mTitleFile != null && (mHd = open(mKeyFile)) != null) {
            mEeKey = mKeyFile;
            mTitle = mTitleFile;
        }
        if (wrongKey()) mTitle = null;
        return mTitle != null;
    }

    /* the hard-drive key sealed in the EEPROM when key opens it */
    private byte[] open(byte[] key) {
        byte[] mark = Arrays.copyOf(mEe, 20), sec = rc4(hmac(key, mark), mEe, 0x14, 0x30);
        return Arrays.equals(hmac(key, sec), mark) ? Arrays.copyOfRange(sec, 8, 24) : null;
    }

    /* the EEPROM key is whichever 16 bytes of the second-stage loader open the EEPROM; the CERT key follows it */
    private byte[] search(byte[] dec) {
        for (int p = 0; p + 32 <= dec.length; p++) {
            byte[] k = Arrays.copyOfRange(dec, p, p + 16), hd = open(k);
            if (hd != null) { mEeKey = k; mHd = hd; return Arrays.copyOfRange(dec, p + 16, p + 32); }
        }
        return null;
    }

    private byte[] xbe() {
        byte[] x = null;
        if (mXbe.length() < 64 << 20) x = read(mXbe);
        return x != null && x.length >= 0x200 && x[0] == 'X' && x[1] == 'B' && x[2] == 'E' && x[3] == 'H' ? x : null;
    }

    /* as the Xbox's kernel makes them when the game starts */
    private byte[] titleKeys(byte[] cert) {
        byte[] x = xbe(), out = new byte[288];
        if (x == null) return null;
        int c = rd32(x, 0x118) - rd32(x, 0x104);
        if (c < 0 || c + 0x1D0 > x.length) return null;
        for (int i = 0; i < 18; i++)
            System.arraycopy(hmac(cert, Arrays.copyOfRange(x, c + 0xB0 + 16 * i, c + 0xC0 + 16 * i)), 0, out, 16 * i, 16);
        return out;
    }

    private static byte[] xbeVa(byte[] x, int va) {
        int sec = rd32(x, 0x120) - rd32(x, 0x104), n = rd32(x, 0x11C);
        for (int i = 0; i < n && sec + i * 0x38 + 0x38 <= x.length; i++) {
            int at = sec + i * 0x38 + 4, v = rd32(x, at), raw = rd32(x, at + 8), size = rd32(x, at + 12);
            if (v <= va && va + 16 <= v + size && raw + (va - v) + 16 <= x.length)
                return Arrays.copyOfRange(x, raw + (va - v), raw + (va - v) + 16);
        }
        return null;
    }

    /* did this console's hard-drive key sign one of the accounts handed over? */
    private boolean accountsOurs() {
        byte[] x = xbe(), k1 = x == null ? null : xbeVa(x, XO_K1_VA), k2 = x == null ? null : xbeVa(x, XO_K2_VA);
        if (k1 == null || k2 == null) return false;
        byte[] dk = new byte[24];
        System.arraycopy(hmac(k1, mHd), 0, dk, 0, 4);
        System.arraycopy(hmac(k2, mHd), 0, dk, 4, 20);
        for (int i = 0; i < 8; i++) {
            int e = 2 * 512 + HDR + 12 * i, r = (3 + i) * 512 + HDR;
            if (rd32(mAccounts, e) == 0) continue;
            byte[] rec = Arrays.copyOfRange(mAccounts, r, r + 0x6C);
            try {
                Cipher c = Cipher.getInstance("DESede/CBC/NoPadding");
                c.init(Cipher.DECRYPT_MODE, new SecretKeySpec(dk, "DESede"), new IvParameterSpec(mAccounts, e + 4, 8));
                System.arraycopy(c.doFinal(rec, 0x50, 0x10), 0, rec, 0x50, 0x10);
            } catch (GeneralSecurityException ex) { return false; }
            if (Arrays.equals(Arrays.copyOf(hmac(mHd, Arrays.copyOf(rec, 0x64)), 8), Arrays.copyOfRange(rec, 0x64, 0x6C))) return true;
        }
        return false;
    }

    /* ---- saving ---- */
    boolean saveIdentity() {
        if (!verified()) return false;
        mDir.mkdirs();
        StringBuilder h = new StringBuilder("XboxHDKey: ");
        for (byte b : mHd) h.append(String.format(java.util.Locale.ROOT, "%02X", b));
        return mSavedState = write(new File(mDir, "eeprom.bin"), mEe)
                && write(new File(mDir, "hddinfo.txt"), h.append("\r\n").toString().getBytes(java.nio.charset.StandardCharsets.US_ASCII))
                && write(new File(mDir, "eepromkey.bin"), mEeKey) && write(new File(mDir, "titlekeys.bin"), mTitle);
    }

    /* 1 the accounts handed over are added, 0 there are none, -1 another console's, -2 not written */
    int saveAccounts() {
        if (mAccounts == null || !verified()) return 0;
        byte[] s = mAccounts;
        if (!accountsOurs()) { mAccounts = null; return -1; }
        mAccounts = null;
        byte[] cfg = new byte[16 * 512], old = read(mDisk);
        if (old != null) {
            System.arraycopy(old, 0, cfg, 0, Math.min(old.length, cfg.length));
            File bak = new File(mDisk.getPath() + ".before-insignia-setup");
            if (!bak.exists()) write(bak, old);
        }
        System.arraycopy(s, 0, cfg, 512, s.length);
        return write(mDisk, cfg) ? 1 : -2;
    }

    /* the gamertags in DiskConfig.bin */
    ArrayList<String> gamertags() {
        ArrayList<String> a = new ArrayList<>();
        byte[] d = read(mDisk);
        for (int i = 4; d != null && i < 12 && (i + 1) * 512 <= d.length; i++) {
            StringBuilder t = new StringBuilder();
            for (int k = 24; k < 40 && d[i * 512 + k] >= 32 && d[i * 512 + k] < 127; k++) t.append((char) d[i * 512 + k]);
            if (t.length() > 0 && !t.toString().startsWith("SN.")) a.add(t.toString());
        }
        return a;
    }

    /* before a recovery writes it */
    void backupAccounts() {
        byte[] d = read(mDisk);
        if (d != null) write(new File(mSave, "DiskConfig.before-recovery.bin"), d);
    }

    static byte[] read(File f) {
        if (!f.isFile()) return null;
        try (InputStream in = new FileInputStream(f)) { return read(in, 64 << 20); }
        catch (IOException e) { return null; }
    }

    /* everything in it, null when that is more than most */
    static byte[] read(InputStream in, int most) throws IOException {
        java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
        byte[] b = new byte[1 << 16];
        int r;
        while ((r = in.read(b)) > 0) {
            if (out.size() + r > most) return null;
            out.write(b, 0, r);
        }
        return out.toByteArray();
    }

    /* whole or not at all */
    private static boolean write(File f, byte[] b) {
        File tmp = new File(f.getPath() + ".new");
        try (FileOutputStream out = new FileOutputStream(tmp)) {
            out.write(b);
            out.getFD().sync();
        } catch (IOException e) { tmp.delete(); return false; }
        return tmp.renameTo(f);
    }

    /* ---- the formats ---- */
    private static int rd32(byte[] b, int at) {
        return (b[at] & 255) | (b[at + 1] & 255) << 8 | (b[at + 2] & 255) << 16 | (b[at + 3] & 255) << 24;
    }

    private static int sum(byte[] b, int from, int to) {
        long high = 0, low = 0;
        for (; from < to; from += 4) {
            long t = low + (rd32(b, from) & 0xFFFFFFFFL);
            high += t >>> 32;
            low = t & 0xFFFFFFFFL;
        }
        return (int) ~(high + low);
    }

    private static boolean sectorOk(byte[] s) {
        if (rd32(s, 0) != 0x79132568 || rd32(s, 0x1FC) != 0xAA550000) return false;
        long t = 0;
        for (int i = 0; i < 512; i += 4) if (i != 0x1F8) t += rd32(s, i) & 0xFFFFFFFFL;
        t = (t & 0xFFFFFFFFL) + (t >>> 32);
        t = (t & 0xFFFFFFFFL) + (t >>> 32);
        return (int) ~t == rd32(s, 0x1F8);
    }

    private static byte[] at(FileChannel f, long off, int n) throws IOException {
        ByteBuffer b = ByteBuffer.allocate(n);
        while (b.hasRemaining()) {
            int r = f.read(b, off + b.position());
            if (r <= 0) throw new IOException("short");
        }
        return b.array();
    }

    private static byte[] sector(FileChannel f, long lba) throws IOException {
        ByteBuffer h = ByteBuffer.wrap(at(f, 0, 48));
        long off = lba * 512;
        if (h.getInt(0) != 0x514649FB) return at(f, off, 512);          /* "QFI\xfb" */
        int bits = h.getInt(20), l2 = bits - 3;
        if (h.getInt(32) != 0 || bits < 9 || bits > 21) throw new IOException("qcow2");
        long l1i = off >> (bits + l2);
        if (l1i >= h.getInt(36)) throw new IOException("qcow2");
        long l1 = ByteBuffer.wrap(at(f, h.getLong(40) + l1i * 8, 8)).getLong() & 0x00FFFFFFFFFFFE00L;
        if (l1 == 0) return new byte[512];
        long e = ByteBuffer.wrap(at(f, l1 + ((off >> bits) & ((1L << l2) - 1)) * 8, 8)).getLong();
        if ((e >> 62 & 1) != 0) throw new IOException("compressed");
        long c = e & 0x00FFFFFFFFFFFE00L;
        return c == 0 ? new byte[512] : at(f, c + (off & ((1L << bits) - 1)), 512);
    }

    private static byte[] hex(String s) {
        byte[] out = new byte[16];
        int n = 0;
        for (int i = 0; i < s.length() && n < 32; i++) {
            int d = Character.digit(s.charAt(i), 16);
            if (d < 0) continue;
            out[n / 2] |= (byte) ((n & 1) == 0 ? d << 4 : d);
            n++;
        }
        return n == 32 ? out : null;
    }

    private static byte[] sha1(byte[] b) {
        try { return MessageDigest.getInstance("SHA-1").digest(b); }
        catch (GeneralSecurityException e) { throw new IllegalStateException(e); }
    }

    private static final ThreadLocal<Mac> MAC = new ThreadLocal<>();
    private static byte[] hmac(byte[] key, byte[] data) {
        try {
            Mac m = MAC.get();
            if (m == null) MAC.set(m = Mac.getInstance("HmacSHA1"));
            m.init(new SecretKeySpec(key, "HmacSHA1"));
            return m.doFinal(data);
        } catch (GeneralSecurityException e) { throw new IllegalStateException(e); }
    }

    private static byte[] rc4(byte[] key, byte[] data, int from, int to) {
        int[] s = new int[256];
        byte[] out = new byte[to - from];
        int i, j = 0, t;
        for (i = 0; i < 256; i++) s[i] = i;
        for (i = 0; i < 256; i++) { t = s[i]; j = j + t + (key[i % key.length] & 255) & 255; s[i] = s[j]; s[j] = t; }
        i = j = 0;
        for (int k = 0; k < out.length; k++) {
            i = i + 1 & 255; t = s[i]; j = j + t & 255; s[i] = s[j]; s[j] = t;
            out[k] = (byte) (data[from + k] ^ s[s[i] + t & 255]);
        }
        return out;
    }
}
