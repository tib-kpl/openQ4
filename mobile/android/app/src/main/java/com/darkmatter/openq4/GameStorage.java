// SPDX-License-Identifier: GPL-3.0-or-later
package com.darkmatter.openq4;

import android.content.Context;
import android.os.Environment;
import java.io.File;
import java.util.ArrayList;
import java.util.List;

/** Where the retail game data lives: the app's own folder on internal storage (default) or on the SD card. */
final class GameStorage {
    static final String PREF = "storage_dir";

    private GameStorage() {}

    /** Mounted app-specific volumes; index 0 is internal storage, the others are SD cards or USB drives. */
    static List<File> volumes(Context context) {
        List<File> volumes = new ArrayList<>();
        File[] dirs = context.getExternalFilesDirs(null);
        if (dirs == null) return volumes;
        for (File dir : dirs)
            if (dir != null && Environment.MEDIA_MOUNTED.equals(Environment.getExternalStorageState(dir))) volumes.add(dir);
        return volumes;
    }

    /** The chosen volume, or the internal one when nothing was chosen or the chosen card is gone. */
    static File root(Context context) {
        String saved = context.getSharedPreferences("setup", Context.MODE_PRIVATE).getString(PREF, "");
        if (!saved.isEmpty())
            for (File dir : volumes(context))
                if (dir.getAbsolutePath().equals(saved)) return dir;
        return context.getExternalFilesDir(null);
    }

    static boolean isInternal(Context context, File dir) {
        File internal = context.getExternalFilesDir(null);
        return internal != null && internal.getAbsolutePath().equals(dir.getAbsolutePath());
    }
}
