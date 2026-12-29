package org.automodellista.recomp;

import android.app.Activity;
import android.content.ClipData;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.File;
import java.io.FileInputStream;
import java.util.ArrayList;

/* Setup Insignia on Android: opened from the settings menu's XBOX LIVE page. The player's own console identity, from
 * their backup files or a PC install's SaveData folder, and their Insignia account (Identity.java). The game is closed
 * while it is open (RestartActivity goes from one to the other), as it reads the identity at its start. */
public class IdentityActivity extends Activity {
    private static final int PICK_FILES = 1, PICK_FOLDER = 2, RECOVER = 3;
    private static final String T_TITLE = "Xbox Live (Insignia)";
    private static final String T_ABOUT = "Play online through Insignia with your own Xbox console's identity and your Insignia account. Your files are checked on this device and are not sent anywhere.\n\nChoose, in any order: the EEPROM backup, the BIOS and the MCPX boot ROM of your console. Or choose the SaveData folder of a PC install of Auto Modellista Recomp where Insignia is set up.";
    private static final String T_FILES = "Choose files";
    private static final String T_FOLDER = "Choose a folder";
    private static final String T_RECOVER = "Recover account from Insignia";
    private static final String T_START = "Start the game";
    private static final String T_EEPROM = "1. Your console's EEPROM backup (eeprom.bin, 256 bytes): needed.";
    private static final String T_READ = "1. EEPROM read, serial number ending in";
    private static final String T_BAD = "That EEPROM backup is damaged: its checksums are wrong.";
    private static final String T_PROOF = "2. Your console's BIOS and MCPX boot ROM (or a PC install's SaveData folder): needed to check the EEPROM and make the game's keys.";
    private static final String T_BIOS = "2. BIOS read. Still needed: the MCPX boot ROM (512 bytes) of the same console.";
    private static final String T_MCPX = "2. MCPX boot ROM read. Still needed: the BIOS of the same console.";
    private static final String T_BOTH = "2. BIOS and MCPX boot ROM read.";
    private static final String T_LOCKED = "That BIOS and boot ROM do not open this EEPROM. Use the ones from the same console.";
    private static final String T_VERIFIED = "2. Verified: this is a real console's identity. It is saved.";
    private static final String T_WRONG_KEY = "The hard-drive key in that file is another console's.";
    private static final String T_ACCOUNTS = "3. Xbox Live account:";
    private static final String T_NO_ACCOUNT = "3. No Xbox Live account yet. Recover yours with your gamertag and the 16-digit number from your insignia.live Web Dashboard.";
    private static final String T_OTHERS = "The accounts in that file belong to another console, so they were not added.";
    private static final String T_NOTHING = "None of that could be used. Choose the EEPROM backup, the BIOS, the MCPX boot ROM, hddinfo.txt or DiskConfig.bin.";
    private static final String T_NOT_SAVED = "It could not be saved. Is the storage full?";
    private static final String T_TAG = "Gamertag";
    private static final String T_NUMBER = "16-digit number";
    private static final String T_ENTER = "Enter your gamertag and the full 16-digit number from your insignia.live Web Dashboard.";
    private static final String T_FETCHING = "Fetching your account from Insignia.\nThis takes up to a minute or two.";
    private static final String T_DONE = "Your account is recovered.";
    private static final String T_LOGON = "Insignia did not sign this console in. Check the internet connection, and that this console's identity is not online anywhere else.";
    private static final String T_TIMEOUT = "No answer from Insignia. Check the internet connection and try again.";
    private static final String T_REFUSED = "Insignia refused: check the gamertag and the 16-digit number.";
    private static final String T_FULL = "All eight account places are in use.";
    private static final String T_FAILED = "The account could not be recovered.";
    private static final String T_CANCEL = "Cancel";
    private static final String T_READING = "Reading and checking...";
    private static final String T_NO_PICKER = "This device has no file chooser.";

    private TextView mStatus, mError;
    private Identity mId;
    private Button mFiles, mFolder, mRecover, mStart;
    private File mResult;
    private volatile boolean mRunning;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        mResult = new File(getCacheDir(), "recovery");
        mId = new Identity(root());
        mFiles = button(T_FILES, () -> pick(PICK_FILES));
        mFolder = button(T_FOLDER, () -> pick(PICK_FOLDER));
        mRecover = button(T_RECOVER, this::askRecover);
        mStart = button(T_START, this::start);
        build();
        show("");
        (mId.saved() ? mStart : mFiles).requestFocus();
    }

    /* where the game's files and saves are (am_android_boot looks in the same order) */
    private File root() {
        File in = getFilesDir(), ext = getExternalFilesDir(null);
        return !new File(in, "game/default.xbe").isFile() && ext != null && new File(ext, "game/default.xbe").isFile() ? ext : in;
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

    private void build() {
        LinearLayout col = new LinearLayout(this), row = new LinearLayout(this);
        ScrollView s = new ScrollView(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(32), dp(20), dp(32), dp(20));
        text(col, T_TITLE, 24, 0xFFFFFFFF);
        text(col, T_ABOUT, 15, 0xFFC8D0D8);
        for (Button b : new Button[] { mFiles, mFolder, mRecover, mStart }) row.addView(b, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1f));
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

    @Override public void onBackPressed() { if (!mRunning) start(); }

    private void start() {
        startActivity(new Intent(this, SetupActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        finish();
    }

    private void enable(boolean on) {
        for (Button b : new Button[] { mFiles, mFolder, mRecover, mStart }) {
            boolean e = on && (b != mRecover || mId.saved());
            b.setEnabled(e);
            b.setAlpha(e ? 1f : 0.4f);
        }
    }

    /* where things stand, and what went wrong */
    private void show(String error) {
        StringBuilder b = new StringBuilder();
        b.append(mId.hasEeprom() ? T_READ + " ..." + mId.serialEnd() : T_EEPROM).append("\n\n");
        b.append(mId.saved() ? T_VERIFIED : mId.hasBios() && mId.hasMcpx() ? T_BOTH
                : mId.hasProof() ? T_PROOF : mId.hasBios() ? T_BIOS : mId.hasMcpx() ? T_MCPX : T_PROOF);
        if (mId.saved()) {
            ArrayList<String> tags = mId.gamertags();
            b.append("\n\n").append(tags.isEmpty() ? T_NO_ACCOUNT : T_ACCOUNTS + " " + String.join(", ", tags));
        }
        mStatus.setText(b);
        mError.setText(error);
        enable(true);
    }

    private void pick(int what) {
        if (mRunning) return;
        Intent i = new Intent(what == PICK_FILES ? Intent.ACTION_OPEN_DOCUMENT : Intent.ACTION_OPEN_DOCUMENT_TREE);
        if (what == PICK_FILES) {
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("*/*");
            i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        }
        try { startActivityForResult(i, what); }
        catch (Exception e) { mError.setText(T_NO_PICKER); }
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (mId == null) return;
        if (req == RECOVER) { recovered(); return; }
        if (res != RESULT_OK || data == null || mRunning) return;
        final ArrayList<Uri> files = new ArrayList<>();
        final Uri tree = req == PICK_FOLDER ? data.getData() : null;
        ClipData c = data.getClipData();
        if (tree == null) {
            for (int i = 0; c != null && i < c.getItemCount(); i++) files.add(c.getItemAt(i).getUri());
            if (c == null && data.getData() != null) files.add(data.getData());
        }
        mRunning = true;
        enable(false);
        mError.setText("");
        mStatus.setText(T_READING);
        new Thread(() -> {
            String e;
            try {
                if (tree != null) folder(tree, DocumentsContract.getTreeDocumentId(tree), 0, files);
                e = take(files);
            } catch (Exception x) { e = T_NOTHING; }
            final String error = e;
            runOnUiThread(() -> { mRunning = false; show(error); });
        }, "identity").start();
    }

    /* the identity's files in a folder: a PC install's SaveData folder, the install itself, or a folder of backups.
     * titlekeys.bin only from a SaveData folder: another game's (Halo 2's port keeps them in "data") would not do here. */
    private void folder(Uri tree, String id, int depth, ArrayList<Uri> out) {
        ArrayList<String> dirs = new ArrayList<>();
        try (android.database.Cursor c = getContentResolver().query(DocumentsContract.buildChildDocumentsUriUsingTree(tree, id),
                new String[] { DocumentsContract.Document.COLUMN_DOCUMENT_ID, DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                        DocumentsContract.Document.COLUMN_MIME_TYPE, DocumentsContract.Document.COLUMN_SIZE }, null, null, null)) {
            while (c != null && c.moveToNext()) {
                String name = String.valueOf(c.getString(1)).toLowerCase(java.util.Locale.ROOT);
                long size = c.getLong(3);
                if (DocumentsContract.Document.MIME_TYPE_DIR.equals(c.getString(2))) {
                    if (depth == 0 ? name.equals("savedata") || name.equals("identity") : name.equals("identity")) dirs.add(c.getString(0));
                } else if (out.size() < 64 && (name.endsWith(".bin") || name.endsWith(".txt") || name.endsWith(".rom"))
                        && size > 0 && size <= Identity.MAX_FILE && !name.contains("before")
                        && (size != 288 || id.toLowerCase(java.util.Locale.ROOT).contains("savedata")))
                    out.add(DocumentsContract.buildDocumentUriUsingTree(tree, c.getString(0)));
            }
        }
        if (depth < 2) for (String d : dirs) folder(tree, d, depth + 1, out);
    }

    /* what the files are, then the check and the saving: "" or what went wrong */
    private String take(ArrayList<Uri> files) {
        boolean some = false, bad = false;
        ArrayList<byte[]> small = new ArrayList<>();
        ArrayList<Uri> large = new ArrayList<>();
        for (Uri u : files) {
            try (ParcelFileDescriptor p = getContentResolver().openFileDescriptor(u, "r")) {
                byte[] b = p == null ? new byte[0] : Identity.read(new FileInputStream(p.getFileDescriptor()), Identity.MAX_FILE);
                if (b == null) large.add(u); else small.add(b);
            } catch (Exception e) { }
        }
        for (int eeprom = 1; eeprom >= 0; eeprom--)         /* the EEPROM first: a new one drops what belonged to the old */
            for (byte[] b : small)
                if ((b.length == 256 ? 1 : 0) == eeprom) {
                    int k = mId.add(b);
                    some |= k != Identity.NONE && k != Identity.EEPROM_BAD;
                    bad |= k == Identity.EEPROM_BAD;
                }
        for (Uri u : large)
            try (ParcelFileDescriptor p = getContentResolver().openFileDescriptor(u, "r");
                 FileInputStream in = new FileInputStream(p.getFileDescriptor())) {
                some |= mId.addDrive(in.getChannel()) != Identity.NONE;
            } catch (Exception e) { }
        if (bad) return T_BAD;
        if (!some) return T_NOTHING;
        if (!mId.verify()) return !mId.hasEeprom() || !mId.hasProof() ? "" : mId.wrongKey() ? T_WRONG_KEY : T_LOCKED;
        if (!mId.saveIdentity()) return T_NOT_SAVED;
        int r = mId.saveAccounts();
        return r == -1 ? T_OTHERS : r == -2 ? T_NOT_SAVED : "";
    }

    /* ---- an account from Insignia (RecoverActivity runs the game for it) ---- */
    private EditText field(String hint, int type) {
        EditText e = new EditText(this);
        e.setHint(hint);
        e.setSingleLine(true);
        e.setInputType(type);           /* after setSingleLine, which would show the number again */
        e.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO);
        return e;
    }

    private void askRecover() {
        if (mRunning || !mId.saved()) return;
        final EditText tag = field(T_TAG, InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        final EditText number = field(T_NUMBER, InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_VARIATION_PASSWORD);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(20), dp(8), dp(20), 0);
        col.addView(tag);
        col.addView(number);
        new android.app.AlertDialog.Builder(this).setTitle(T_RECOVER).setView(col)
                .setPositiveButton(android.R.string.ok, (d, w) -> {
                    String t = tag.getText().toString().trim(), n = number.getText().toString().replaceAll("[^0-9]", "");
                    if (!t.matches("[ -~]{1,15}") || n.length() != 16) { mError.setText(T_ENTER); return; }
                    mResult.delete();
                    mId.backupAccounts();
                    mError.setText("");
                    startActivityForResult(new Intent(this, RecoverActivity.class).putExtra("tag", t).putExtra("number", n)
                            .putExtra("result", mResult.getPath()).putExtra("text", T_FETCHING)
                            .putExtra("cancel", T_CANCEL), RECOVER);
                })
                .setNegativeButton(T_CANCEL, null).show();
    }

    /* the game's process has ended: its answer (am_account.h's numbers) */
    private void recovered() {
        byte[] b = Identity.read(mResult);
        int r = 19;
        if (b != null) try { r = Integer.parseInt(new String(b, java.nio.charset.StandardCharsets.US_ASCII).trim()); } catch (NumberFormatException e) { }
        mResult.delete();
        show(r == 0 ? "" : r == 11 ? T_LOGON : r == 12 ? T_TIMEOUT : r == 13 ? T_REFUSED : r == 14 ? T_NOT_SAVED
                : r == 15 ? T_FULL : T_FAILED);
        if (r == 0) {
            mStatus.setText(T_DONE + "\n\n" + mStatus.getText());
            mStart.requestFocus();
        }
    }
}
