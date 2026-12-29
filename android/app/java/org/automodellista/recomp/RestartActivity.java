package org.automodellista.recomp;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.os.Process;

/* Starts the game again after a setting that needs it (the language), or opens Insignia setup in its place ("insignia"). In a process of its own: it ends the game's,
 * whose memory is laid out once and for all at the start, and opens the app afresh. */
public class RestartActivity extends Activity {
    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        int pid = getIntent().getIntExtra("pid", 0);
        if (pid != 0 && pid != Process.myPid()) Process.killProcess(pid);
        startActivity(new Intent(this, getIntent().getBooleanExtra("insignia", false) ? IdentityActivity.class : SetupActivity.class)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK));
        finish();
        Runtime.getRuntime().exit(0);
    }
}
