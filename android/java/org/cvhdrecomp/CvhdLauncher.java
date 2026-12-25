package org.cvhdrecomp;

import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import android.view.Display;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.List;

/* First screen: storage access, the game files, the title update and the DLC
 * packages, checked before the game starts. Built in code: the APK has no
 * layout resources. */
public class CvhdLauncher extends Activity {
    /* Config, logs, saves and the game live here and stay after an uninstall. */
    static final File DIR = new File(Environment.getExternalStorageDirectory(), "CastlevaniaHD");

    private static final int TITLE = 0x58410A7A, DLC = 0x2, TITLE_UPDATE = 0xB0000;

    private TextView status;
    private Button grant, start;
    private CheckBox second;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        int pad = (int) (16 * getResources().getDisplayMetrics().density);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(pad, pad, pad, pad);

        status = new TextView(this);
        status.setTextSize(15);
        status.setPadding(0, 0, 0, pad);
        col.addView(status);

        grant = new Button(this);
        grant.setText("Allow all files access");
        grant.setOnClickListener(v -> askStorage());
        col.addView(grant);

        SharedPreferences prefs = getPreferences(MODE_PRIVATE);
        second = new CheckBox(this);
        second.setChecked(prefs.getBoolean(CvhdActivity.SECOND_SCREEN, true));
        second.setOnCheckedChangeListener((v, on) ->
                prefs.edit().putBoolean(CvhdActivity.SECOND_SCREEN, on).apply());
        col.addView(second);

        start = new Button(this);
        start.setText("Start");
        start.setOnClickListener(v -> startActivity(new Intent(this, CvhdActivity.class)
                .putExtra(CvhdActivity.SECOND_SCREEN, second.isChecked())));
        col.addView(start);

        ScrollView sv = new ScrollView(this);
        sv.setFitsSystemWindows(true);
        sv.addView(col);
        setContentView(sv);
    }

    @Override
    protected void onResume() {
        super.onResume();
        refresh();
    }

    private void askStorage() {
        try {
            startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + getPackageName())));
        } catch (Exception e) {
            startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
        }
    }

    /* The content type of an STFS package of this game, or 0 (the same checks as src/package_installer.cpp). */
    static int packageType(File f) {
        try (RandomAccessFile r = new RandomAccessFile(f, "r")) {
            r.seek(0x344);
            int type = r.readInt();
            r.seek(0x360);
            return r.readInt() == TITLE && (type == DLC || type == TITLE_UPDATE) ? type : 0;
        } catch (IOException e) {
            return 0;                                       /* shorter than a package header, or unreadable */
        }
    }

    private void refresh() {
        boolean storage = Environment.isExternalStorageManager();
        File xex = new File(DIR, "game/default.xex"), data = new File(DIR, "game/data");
        File install = new File(DIR, "install"), log = new File(DIR, "logs/install.log");
        boolean game = storage && xex.isFile() && data.isDirectory();
        boolean update = new File(DIR, "game/default.xexp").isFile() && new File(DIR, "update/data").isDirectory();
        if (storage) {                                      /* so the user sees where the files go */
            new File(DIR, "game").mkdirs();
            install.mkdirs();
        }
        int dlc = 0, updates = 0, other = 0;
        File[] files = install.listFiles(File::isFile);
        for (File f : files == null ? new File[0] : files) {
            int type = packageType(f);
            if (type == DLC) dlc++;
            else if (type == TITLE_UPDATE) updates++;
            else other++;
        }
        boolean vulkan = getPackageManager().hasSystemFeature(
                PackageManager.FEATURE_VULKAN_HARDWARE_VERSION, 0x401000);

        StringBuilder s = new StringBuilder();
        s.append(storage ? "\u2713 All files access\n"
                : "\u2717 All files access: needed for the game folder, the saves and the logs\n");
        if (game)
            s.append("\u2713 Game found: ").append(DIR).append("/game\n");
        else
            s.append("\u2717 No game files. Copy your own unpacked game so that these exist:\n   ")
                    .append(xex).append("\n   ").append(data).append("/\n");
        if (update)
            s.append("\u2713 Title update installed\n");
        else if (updates > 0)
            s.append("\u2713 Title update: will be installed at the next start\n");
        else
            s.append("\u2717 No title update (needed). Copy its package (TU_..., as it is) into\n   ")
                    .append(install).append("/\n");
        if (dlc > 0)
            s.append("\u2713 DLC packages to install at the next start: ").append(dlc).append('\n');
        if (other > 0)
            s.append("! Files in install/ that are not packages of this game: ").append(other).append('\n');
        if (dlc + updates > 0)
            s.append("   The next start unpacks them first: the screen stays black until this ends.\n");
        s.append(vulkan ? "\u2713 Vulkan 1.1\n"
                : "! The system does not report Vulkan 1.1; the game will probably not start\n");
        if (log.isFile())
            try {
                s.append("\nLast installation:\n").append(
                        new String(Files.readAllBytes(log.toPath()), StandardCharsets.UTF_8));
            } catch (IOException e) {
                s.append(e.getMessage()).append('\n');
            }
        s.append("\nDLC: copy the package files, as they are, into ").append(install).append("/\n\n")
                .append("Controls: on screen, or a gamepad (the on-screen pad hides while one is connected; "
                + "a touch shows it).\nThe phone's own Back, pressed twice, quits.\n\nLogs: ")
                .append(DIR).append("/logs");
        status.setText(s);
        grant.setEnabled(!storage);
        start.setEnabled(game && (update || updates > 0));

        List<Display> others = SecondScreen.others(this);
        second.setVisibility(others.isEmpty() ? View.GONE : View.VISIBLE);
        if (!others.isEmpty())
            second.setText("Panel on the second screen (" + others.get(0).getName() + "): buttons, "
                    + "subweapon experience, achievements");
    }
}
