package org.cvhdrecomp;

import android.app.Activity;
import android.app.Presentation;
import android.graphics.Color;
import android.hardware.display.DisplayManager;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Display;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.List;

/* A panel on a second display while the game runs (AYN Thor: the bottom
 * screen): pad buttons, the subweapon experience setting and the achievements.
 * It shows nothing from the game's own state (HP, map, items): no address of
 * those is known for certain. Without a second display it does nothing. */
final class SecondScreen implements DisplayManager.DisplayListener {
    static native void nativeButtons(int buttons);          /* XInput wButtons bits held on the panel */
    static native int nativeSubweaponExp(int value);        /* 0 = read; returns 0 before the game runs */
    static native String nativeAchievements();              /* unlocked, name, description, points per line */

    private static final int[] EXP = { 1, 2, 5, 10 };       /* as the Switch menu */

    private final Activity activity;
    private final DisplayManager displays;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Runnable refresh = this::refresh;
    private boolean started, refused;
    private Presentation panel;
    private Button exp;
    private TextView list;
    private String shown;
    private int held;

    SecondScreen(Activity activity) {
        this.activity = activity;
        displays = activity.getSystemService(DisplayManager.class);
    }

    /* The displays the activity is not on, those made for presentations first.
     * A built-in second screen need not have that flag, so the others follow. */
    static List<Display> others(Activity a) {
        List<Display> out = new ArrayList<>();
        int own = a.getDisplay() == null ? Display.DEFAULT_DISPLAY : a.getDisplay().getDisplayId(), first = 0;
        for (Display d : a.getSystemService(DisplayManager.class).getDisplays())
            if (d.getDisplayId() != own && d.isValid() && d.getState() != Display.STATE_OFF)
                out.add((d.getFlags() & Display.FLAG_PRESENTATION) != 0 ? first++ : out.size(), d);
        return out;
    }

    void start() {
        started = true;
        displays.registerDisplayListener(this, handler);
        show();
    }

    void stop() {
        started = false;
        displays.unregisterDisplayListener(this);
        if (panel != null)
            panel.dismiss();                                /* closed() follows */
    }

    @Override public void onDisplayAdded(int id) { show(); }
    @Override public void onDisplayChanged(int id) { show(); }
    @Override public void onDisplayRemoved(int id) { }      /* the Presentation closes itself */

    private void show() {
        if (!started || panel != null)
            return;
        for (Display d : others(activity)) {
            Presentation p = new Presentation(activity, d,
                    android.R.style.Theme_DeviceDefault_NoActionBar_Fullscreen);
            /* Never the focus: SDL pauses the game when its window loses it, and the gamepad follows it. */
            p.getWindow().addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                    | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            p.setContentView(build(p));
            p.setOnDismissListener(x -> closed());
            try {
                p.show();
            } catch (WindowManager.InvalidDisplayException e) {
                String why = "No panel on " + d.getName() + ": " + e.getMessage();
                Log.w("cvhd", why);
                if (!refused)
                    Toast.makeText(activity, why, Toast.LENGTH_LONG).show();
                refused = true;
                continue;
            }
            panel = p;
            shown = null;
            refresh();
            return;
        }
    }

    private void closed() {
        panel = null;
        handler.removeCallbacks(refresh);
        held = 0;
        nativeButtons(0);
        handler.postDelayed(this::show, 500);               /* the display only changed: show it again */
    }

    private View build(Presentation p) {
        int pad = (int) (12 * p.getResources().getDisplayMetrics().density);
        LinearLayout col = new LinearLayout(p.getContext());
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(pad, pad, pad, pad);
        col.setBackgroundColor(Color.BLACK);

        LinearLayout row = new LinearLayout(p.getContext());
        button(row, "BACK", TouchPadView.BACK);
        button(row, "START", TouchPadView.START);
        button(row, "LB", TouchPadView.LB);
        button(row, "RB", TouchPadView.RB);
        button(row, "R3", TouchPadView.RTHUMB);
        col.addView(row);

        exp = new Button(p.getContext());
        exp.setOnClickListener(v -> {
            int now = nativeSubweaponExp(0), next = EXP[0];
            if (now == 0)
                return;
            for (int e : EXP)
                if (e > now) {
                    next = e;
                    break;
                }
            label(nativeSubweaponExp(next));
        });
        col.addView(exp);

        list = new TextView(p.getContext());
        list.setTextSize(15);
        list.setTextColor(Color.LTGRAY);
        list.setPadding(0, pad, 0, 0);
        ScrollView scroll = new ScrollView(p.getContext());
        scroll.addView(list);
        col.addView(scroll);
        return col;
    }

    private void button(LinearLayout row, String name, int bit) {
        Button b = new Button(row.getContext());
        b.setText(name);
        b.setOnTouchListener((v, e) -> {
            int action = e.getActionMasked();
            if (action == MotionEvent.ACTION_DOWN)
                held |= 1 << bit;
            else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL)
                held &= ~(1 << bit);
            else
                return false;
            nativeButtons(held);
            return false;                                   /* the button still draws its pressed state */
        });
        row.addView(b, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
    }

    private void label(int value) {
        exp.setText(value == 0 ? "SUBWEAPON EXP" : "SUBWEAPON EXP X" + value);
        exp.setEnabled(value != 0);
    }

    private void refresh() {
        handler.postDelayed(refresh, 2000);
        label(nativeSubweaponExp(0));
        String now = nativeAchievements();
        if (now.equals(shown))
            return;
        shown = now;
        StringBuilder s = new StringBuilder();
        int all = 0, done = 0;
        for (String line : now.split("\n")) {
            String[] f = line.split("\t");
            if (f.length < 4)
                continue;
            boolean unlocked = f[0].equals("1");
            all++;
            done += unlocked ? 1 : 0;
            s.append(unlocked ? "\n\u2713 " : "\n\u25CB ").append(f[1]).append(" (").append(f[3]).append(")\n    ")
                    .append(f[2]).append('\n');
        }
        list.setText(all == 0 ? "" : "Achievements " + done + " of " + all + "\n" + s);
    }
}
