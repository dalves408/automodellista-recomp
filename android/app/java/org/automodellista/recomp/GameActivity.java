package org.automodellista.recomp;

import android.content.Context;
import android.content.Intent;
import android.net.wifi.WifiManager;
import android.os.Bundle;
import android.view.WindowManager;
import org.libsdl.app.SDLActivity;

/* The game: SDL's activity running libmain.so (src/linux/main_linux.c, src/android/am_android.c). */
public class GameActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL3", "main" };
    }

    private WifiManager.MulticastLock mBroadcasts;
    private WifiManager.WifiLock mFast;

    /* From the game's thread (am_android.c), when System Link is chosen or left. Wi-Fi drops the broadcasts that other
     * players' games are found by, and naps between packets, unless an app asks it not to; both cost battery, so only
     * for as long as they are needed. */
    public void setLinkPlay(boolean on) {
        try {
            if (mBroadcasts == null) {
                WifiManager w = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
                mBroadcasts = w.createMulticastLock("automodellista:link");
                mBroadcasts.setReferenceCounted(false);
                mFast = w.createWifiLock(WifiManager.WIFI_MODE_FULL_LOW_LATENCY, "automodellista:link");
                mFast.setReferenceCounted(false);
            }
            if (on) { mBroadcasts.acquire(); mFast.acquire(); }
            else { mBroadcasts.release(); mFast.release(); }
        } catch (RuntimeException e) {
            android.util.Log.w("automodellista", "Wi-Fi locks: " + e);
        }
    }

    /* The settings menu's TEXTURES page: 0 look at the folder, 1 download and install the pack, -1 stop. */
    public boolean textures(String root, int what) { return TextureJob.go(getApplicationContext(), root, what); }

    /* The game started again after a setting that needs it (the language). */
    public void restartSoon() {
        startActivity(new Intent(this, RestartActivity.class).putExtra("pid", android.os.Process.myPid())
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    /* The settings menu's XBOX LIVE page: Insignia setup, with the game closed. */
    public void openInsignia() {
        startActivity(new Intent(this, RestartActivity.class).putExtra("pid", android.os.Process.myPid())
            .putExtra("insignia", true).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    /* The settings menu's REPORT page: the logs in one ZIP. The page's words (ReportActivity.TEXT) in the menu's language. */
    public void openReport(String[] text) {
        ReportActivity.saveText(this, text);
        startActivity(new Intent(this, ReportActivity.class).putExtra("text", text));
    }

    /* A Retroid handheld's "controller style": Xbox flips A with B and X with Y (1), Retro leaves them as marked (0). 1: Retro, 0: Xbox, -1: not known. */
    public int retroStyle() {
        try {
            return android.provider.Settings.System.getInt(getContentResolver(), "flip_button_layout", 0) == 0 ? 1 : 0;
        } catch (RuntimeException e) {
            return -1;
        }
    }

    /* The game makes 60 pictures a second. A 90 or 120 Hz screen set to 60 shows each for the same time and takes less
     * power. 0: the device's own choice, which also stays when it has no such rate. */
    public void setScreenRate(final int hz) {
        runOnUiThread(new Runnable() { public void run() {
            android.view.Display d = getWindowManager().getDefaultDisplay();
            android.view.Display.Mode now = d.getMode();
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.preferredDisplayModeId = 0;
            if (hz > 0)
                for (android.view.Display.Mode m : d.getSupportedModes())
                    if (m.getPhysicalWidth() == now.getPhysicalWidth() && m.getPhysicalHeight() == now.getPhysicalHeight()
                        && Math.abs(m.getRefreshRate() - hz) < 0.6f)
                        lp.preferredDisplayModeId = m.getModeId();
            getWindow().setAttributes(lp);
            android.util.Log.i("automodellista", "screen was " + now.getRefreshRate() + " Hz, asked for mode " + lp.preferredDisplayModeId);
        } });
    }

    /* Quit from the menu: off the list of recent apps too; the process ends right after. */
    public void quitApp() {
        runOnUiThread(new Runnable() { public void run() { finishAndRemoveTask(); } });
    }

    @Override
    protected void onDestroy() {
        setLinkPlay(false);
        super.onDestroy();
    }

    @Override
    protected void onCreate(Bundle state) {
        BorderActivity.unpack(this);           /* before the game looks for them */
        WindowManager.LayoutParams lp = getWindow().getAttributes();
        if (android.os.Build.VERSION.SDK_INT >= 28)
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        getWindow().setAttributes(lp);
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }
}
