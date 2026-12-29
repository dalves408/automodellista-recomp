package org.automodellista.recomp;

import android.content.Intent;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.system.Os;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;

/* An Xbox Live account fetched from Insignia: the game run once in a process of its own (am_account.c, AM_ACCT=recover),
 * behind a page that says so. It signs this console in, asks for the account, writes DiskConfig.bin, leaves its answer
 * in the file IdentityActivity named and ends. The number goes to the game through a pipe, never into a log or file. */
public class RecoverActivity extends GameActivity {
    private static final long MOST_MS = 300000;

    @Override
    protected void onCreate(Bundle state) {
        Intent i = getIntent();
        String tag = i.getStringExtra("tag"), number = i.getStringExtra("number"), result = i.getStringExtra("result");
        i.removeExtra("number");
        if (state != null || tag == null || number == null || result == null) {     /* Android brought it back alone */
            super.onCreate(null);
            end();
            return;
        }
        try {
            ParcelFileDescriptor[] p = ParcelFileDescriptor.createPipe();
            try (FileOutputStream out = new ParcelFileDescriptor.AutoCloseOutputStream(p[1])) {
                out.write((tag + "\n" + number + "\n").getBytes(StandardCharsets.US_ASCII));
            }
            Os.setenv("AM_ACCT", "recover", true);
            Os.setenv("AM_ACCT_INPUT", String.valueOf(p[0].detachFd()), true);
            Os.setenv("AM_ACCT_RESULT", result, true);
        } catch (Exception e) { end(); }
        super.onCreate(state);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setGravity(Gravity.CENTER);
        col.setBackgroundColor(0xFF101418);
        col.setClickable(true);
        TextView t = new TextView(this);
        t.setText(i.getStringExtra("text"));
        t.setTextColor(0xFFFFFFFF);
        t.setTextSize(20);
        t.setGravity(Gravity.CENTER);
        t.setPadding(40, 0, 40, 40);
        col.addView(t);
        Button b = new Button(this);
        b.setText(i.getStringExtra("cancel"));
        b.setOnClickListener(v -> end());
        col.addView(b, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        addContentView(col, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        col.postDelayed(this::end, MOST_MS);
    }

    private void end() {
        finish();
        android.os.Process.killProcess(android.os.Process.myPid());
    }
}
