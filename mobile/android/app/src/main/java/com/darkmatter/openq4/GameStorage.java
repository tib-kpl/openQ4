// SPDX-License-Identifier: GPL-3.0-or-later
package com.darkmatter.openq4;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

/**
 * Where the retail game data lives: the app's own folder on internal storage (default) or on the SD card.
 * The choice is a one-line file in the private files directory, so it needs no Android classes.
 */
final class GameStorage {
    private static final String CHOICE = "storage_dir";

    private GameStorage() {}

    /** The chosen volume, or the internal one when nothing was chosen or the chosen card is gone. */
    static File root(File filesDir, File internal) {
        try {
            File choice = new File(filesDir, CHOICE);
            if (choice.isFile()) {
                File dir = new File(new String(Files.readAllBytes(choice.toPath()), StandardCharsets.UTF_8).trim());
                if (dir.isDirectory() && dir.canWrite()) return dir;
            }
        } catch (IOException | RuntimeException unavailable) {
            // Fall back to internal storage.
        }
        return internal;
    }

    static boolean choose(File filesDir, File dir) {
        try {
            Files.write(new File(filesDir, CHOICE).toPath(), dir.getAbsolutePath().getBytes(StandardCharsets.UTF_8));
            return true;
        } catch (IOException failed) {
            return false;
        }
    }
}
