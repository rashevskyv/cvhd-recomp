package org.cvhdrecomp;

import android.os.Bundle;
import android.os.Process;
import android.os.SystemClock;
import android.system.ErrnoException;
import android.system.Os;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.Toast;

import org.libsdl.app.SDLActivity;

/* The game: SDL's activity in a process of its own (":game"), so every start
 * is a fresh native runtime. */
public class CvhdActivity extends SDLActivity {
    static final String SECOND_SCREEN = "second_screen";     /* extra: show the panel (SecondScreen) */

    private long lastBack;
    private SecondScreen second;

    /* SDL3 is inside librexruntime.so; librexgpu-xenos.so is loaded by the runtime. */
    @Override
    protected String[] getLibraries() {
        return new String[] { "c++_shared", "rexruntime", "main" };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        try {   /* before the native side starts: it takes its folders from these */
            Os.setenv("REX_APP_DIR", CvhdLauncher.DIR.getPath(), true);
            Os.setenv("XDG_DATA_HOME", CvhdLauncher.DIR.getPath() + "/user", true);
            Os.setenv("TMPDIR", getCacheDir().getPath(), true);
        } catch (ErrnoException e) {
            throw new RuntimeException(e);
        }
        super.onCreate(savedInstanceState);
        if (mBrokenLibraries)
            return;                         /* SDL shows why */
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        TouchPadView.nativeInit();
        addContentView(new TouchPadView(this), new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        if (getIntent().getBooleanExtra(SECOND_SCREEN, false))
            second = new SecondScreen(this);
    }

    @Override
    protected void onStart() {
        super.onStart();
        if (second != null)
            second.start();
    }

    @Override
    protected void onStop() {
        if (second != null)
            second.stop();
        super.onStop();
    }

    @Override
    protected void onPause() {
        TouchPadView.rumble(0, 0);
        super.onPause();
    }

    /* The edge gesture is easy to hit while playing: twice within two seconds quits. */
    @Override
    public void onBackPressed() {
        long now = SystemClock.uptimeMillis();
        if (now - lastBack < 2000) {
            finish();
            return;
        }
        lastBack = now;
        Toast.makeText(this, "Press Back again to quit", Toast.LENGTH_SHORT).show();
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();                  /* asks the game to quit and waits up to a second */
        if (isFinishing())
            Process.killProcess(Process.myPid());
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus)
            getWindow().getDecorView().setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                    | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    }
}
