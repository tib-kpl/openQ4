// Standalone host for emileb's Android/GLES support in openQ4.
// SPDX-License-Identifier: GPL-3.0-or-later
package com.darkmatter.openq4;

import android.annotation.TargetApi;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.content.res.AssetManager;
import android.content.res.Configuration;
import android.graphics.Color;
import android.content.res.ColorStateList;
import android.graphics.Insets;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.system.ErrnoException;
import android.system.Os;
import android.hardware.input.InputManager;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.util.Log;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;
import org.libsdl.app.SDLActivity;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/** SDL owns the Activity lifecycle; Meson owns all native compilation. */
public final class OpenQ4Activity extends SDLActivity {
    private boolean setupOpening;
    private static volatile OpenQ4Activity current;

    /** Setup asks the running game to quit; the engine then ends its process (Posix_Exit). */
    static void requestQuit() {
        OpenQ4Activity game = current;
        if (game != null) game.runOnUiThread(() -> { if (!game.isFinishing()) game.finish(); });
    }

    /** The running game's mode, or null when no game Activity exists. */
    static Boolean runningMultiplayer() {
        OpenQ4Activity game = current;
        return game == null ? null : game.getIntent().getBooleanExtra("multiplayer", false);
    }

    /** Called by the engine thread at foreground entry; never calls native code on the UI thread. */
    public float[] getTouchSetup() {
        String saved = getSharedPreferences("setup", MODE_PRIVATE).getString(TouchSettings.SAVED, null);
        return saved == null ? null : TouchSettings.decode(saved).engineValues();
    }

    /** The layout editor's applied record (TouchLayout), read with getTouchSetup; null before the first Apply. */
    public String getTouchLayout() {
        TouchLayout.Record saved = TouchLayout.Record.decode(
                getSharedPreferences("setup", MODE_PRIVATE).getString(TouchLayout.SAVED, null));
        return saved == null ? null : saved.encode();
    }

    /** SDL user message arguments: which setup page the game asked for. */
    static final int SETUP_PAGE_HOME = 0, SETUP_PAGE_TOUCH_LAYOUT = 1;

    /** An unchanged applied revision never overwrites later in-game scale choices. */
    public String getInterfaceSetup() {
        InterfaceSettings saved = InterfaceSettings.decodeOrNull(
                getSharedPreferences("setup", MODE_PRIVATE).getString(InterfaceSettings.SAVED, null));
        Configuration config = getResources().getConfiguration();
        return saved == null ? null : saved.engineValues(config.smallestScreenWidthDp >= 600, config.fontScale);
    }

    /** Landscape either way up, or with the player's Interface choice also portrait (rotation lock respected). */
    static int screenOrientation(InterfaceSettings saved) {
        return saved != null && saved.orientation == InterfaceSettings.ORIENTATION_AUTOMATIC
                ? ActivityInfo.SCREEN_ORIENTATION_FULL_USER : ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE;
    }

    private void applyScreenOrientation() {
        // A headset presents through OpenXR; its window keeps the manifest's landscape.
        int requested = isHeadsetBuild() ? ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
                : screenOrientation(InterfaceSettings.decodeOrNull(
                        getSharedPreferences("setup", MODE_PRIVATE).getString(InterfaceSettings.SAVED, null)));
        if (getRequestedOrientation() != requested) setRequestedOrientation(requested);
    }

    /**
     * SDL calls this from its thread whenever it creates the window. For a
     * resizable window without SDL_HINT_ORIENTATIONS it would request FULL_USER,
     * unlocking portrait regardless of the manifest; the player's choice decides.
     */
    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
        runOnUiThread(this::applyScreenOrientation);
    }

    @Override
    protected boolean onUnhandledMessage(int command, Object param) {
        if (command == COMMAND_FIRST_FRAME) {
            hideLaunchVeil();
            return true;
        }
        if (command != COMMAND_USER) return super.onUnhandledMessage(command, param);
        // SDL delivers user messages on the Android UI thread. Reuse the
        // single-task launcher; never finish/recreate the live game here.
        openSetup(param instanceof Integer ? (Integer) param : SETUP_PAGE_HOME);
        return true;
    }

    /** Start and Select held together, or the on-screen gear when no controller is connected. */
    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        int code = event.getKeyCode();
        if (code == KeyEvent.KEYCODE_BUTTON_START || code == KeyEvent.KEYCODE_BUTTON_SELECT) {
            boolean down = event.getAction() == KeyEvent.ACTION_DOWN;
            if (code == KeyEvent.KEYCODE_BUTTON_START) startHeld = down; else selectHeld = down;
            if (down && startHeld && selectHeld) {
                openSetup(SETUP_PAGE_HOME);
                return true;
            }
        }
        return super.dispatchKeyEvent(event);
    }

    private boolean startHeld, selectHeld;
    private TextView gear;

    private static boolean controllerConnected() {
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice device = InputDevice.getDevice(id);
            if (device == null || device.isVirtual()) continue;
            int sources = device.getSources();
            if ((sources & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                    || (sources & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK) return true;
        }
        return false;
    }

    private void updateGear() {
        if (gear != null) gear.setVisibility(controllerConnected() ? View.GONE : View.VISIBLE);
    }

    private void addGear() {
        gear = new TextView(this);
        gear.setText("⚙");
        gear.setTextSize(28);
        gear.setTextColor(Color.WHITE);
        gear.setAlpha(0.35f);
        gear.setGravity(Gravity.CENTER);
        gear.setContentDescription(getString(R.string.setup_open_menu));
        gear.setOnClickListener(view -> openSetup(SETUP_PAGE_HOME));
        FrameLayout.LayoutParams layout = new FrameLayout.LayoutParams(
            (int) (56 * getResources().getDisplayMetrics().density), (int) (56 * getResources().getDisplayMetrics().density),
            Gravity.TOP | Gravity.END);
        addContentView(gear, layout);
        InputManager manager = (InputManager) getSystemService(INPUT_SERVICE);
        manager.registerInputDeviceListener(new InputManager.InputDeviceListener() {
            @Override public void onInputDeviceAdded(int id) { updateGear(); }
            @Override public void onInputDeviceRemoved(int id) { updateGear(); }
            @Override public void onInputDeviceChanged(int id) { updateGear(); }
        }, null);
        updateGear();
    }

    private void openSetup(int page) {
        if (setupOpening || isFinishing() || mBrokenLibraries || !mActivityCreated) return;
        setupOpening = true;
        try {
            Intent setup = new Intent(this, LauncherActivity.class).putExtra(LauncherActivity.EXTRA_SHOW_MENU, true);
            // The game's Settings > Controls > Touch layout opens the editor itself.
            if (page == SETUP_PAGE_TOUCH_LAYOUT)
                setup.putExtra(LauncherActivity.EXTRA_PAGE, LauncherActivity.PAGE_TOUCH_LAYOUT);
            startActivity(setup);
            Log.i("openQ4", "Opened Android setup from the game");
        } catch (ActivityNotFoundException unavailable) {
            setupOpening = false;
            Log.e("openQ4", "Could not reopen Android setup", unavailable);
            Toast.makeText(this, R.string.setup_open_failed, Toast.LENGTH_LONG).show();
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        setupOpening = false;
        // A new Apply in setup reaches the running game on its return.
        applyScreenOrientation();
        hideSystemBars();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) hideSystemBars();
    }

    // Android tints the focused view with a translucent white "focus highlight"
    // once a D-pad, gamepad or keyboard key is used. The game's surface is the
    // focused view and fills the screen, so the whole picture turned lighter
    // after navigating the settings menu. The engine draws its own focus.
    private static void disableFocusHighlight(View view) {
        if (Build.VERSION.SDK_INT < 26) return;
        view.setDefaultFocusHighlightEnabled(false);
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int i = 0; i < group.getChildCount(); i++) disableFocusHighlight(group.getChildAt(i));
        }
    }

    // SDL only hides the system bars while its window is fullscreen, which the
    // activity window never reports. Keep the game and its menus edge to edge;
    // a swipe from the screen edge shows the bars briefly.
    @SuppressWarnings("deprecation")
    private void hideSystemBars() {
        if (mBrokenLibraries) return;
        if (Build.VERSION.SDK_INT >= 30) {
            // Do not reserve the hidden bars' space around the game's content.
            getWindow().setDecorFitsSystemWindows(false);
            WindowInsetsController controller = getWindow().getInsetsController();
            if (controller == null) return;
            controller.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
            controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        } else {
            getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        StorageSession.INSTANCE.activityCreated(this);
        current = this;
        super.onCreate(savedInstanceState);
        applyScreenOrientation();
        hideSystemBars();
        disableFocusHighlight(getWindow().getDecorView());
        if (!mBrokenLibraries && mLayout != null && Build.VERSION.SDK_INT >= 30) {
            keepOutOfDisplayCutout(mLayout);
        }
        if (!mBrokenLibraries && !isHeadsetBuild()) addGear();
        if (!mBrokenLibraries && mLayout != null) showLaunchVeil();
    }

    /** The engine's message (SDL_SendAndroidMessage) once its window has a frame to show. */
    private static final int COMMAND_FIRST_FRAME = 0x8001;
    /** The engine always sends it; this only keeps the veil from outliving a start that never gets there. */
    private static final long LAUNCH_VEIL_LIMIT_MS = 120_000;
    private View launchVeil;

    // Loading the libraries, mounting the packs and creating the renderer leave
    // the game's surface black for several seconds; show the setup's colours,
    // the name and a spinner until the engine presents its first frame.
    private void showLaunchVeil() {
        LinearLayout veil = new LinearLayout(this);
        veil.setOrientation(LinearLayout.VERTICAL);
        veil.setGravity(Gravity.CENTER);
        veil.setBackgroundColor(0xFF090D09);
        veil.setClickable(true);
        TextView title = new TextView(this);
        title.setText(R.string.app_name);
        title.setTextColor(0xFFEAA944);
        title.setTextSize(32);
        title.setGravity(Gravity.CENTER);
        veil.addView(title);
        ProgressBar spinner = new ProgressBar(this);
        spinner.setIndeterminateTintList(ColorStateList.valueOf(0xFFEAA944));
        LinearLayout.LayoutParams spinnerParams = new LinearLayout.LayoutParams(
                (int) (48 * getResources().getDisplayMetrics().density), (int) (48 * getResources().getDisplayMetrics().density));
        spinnerParams.topMargin = (int) (24 * getResources().getDisplayMetrics().density);
        veil.addView(spinner, spinnerParams);
        TextView label = new TextView(this);
        label.setText(R.string.launch_loading);
        label.setTextColor(0xFFB8B8B0);
        label.setTextSize(16);
        label.setGravity(Gravity.CENTER);
        label.setPadding(0, (int) (12 * getResources().getDisplayMetrics().density), 0, 0);
        veil.addView(label);
        launchVeil = veil;
        mLayout.addView(veil, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        veil.postDelayed(this::hideLaunchVeil, LAUNCH_VEIL_LIMIT_MS);
    }

    private void hideLaunchVeil() {
        View veil = launchVeil;
        if (veil == null) return;
        launchVeil = null;
        veil.animate().alpha(0f).setDuration(200).withEndAction(() -> {
            ViewGroup parent = (ViewGroup) veil.getParent();
            if (parent != null) parent.removeView(veil);
        }).start();
    }

    /**
     * The campaign the player left (written by the engine once it has started): a switch to
     * The Awakening takes minutes on a handheld, so it is mounted directly. The marker is
     * removed here and written again after a successful start, so a failed start falls back.
     */
    private static String startupGameDir(File saveRoot, boolean multiplayer) {
        File marker = new File(saveRoot, "lastcampaign.txt");
        String campaign = "";
        try {
            if (marker.isFile()) {
                try (InputStream in = new java.io.FileInputStream(marker)) {
                    byte[] buffer = new byte[64];
                    int length = in.read(buffer);
                    campaign = length > 0 ? new String(buffer, 0, length, java.nio.charset.StandardCharsets.UTF_8).trim() : "";
                }
                //noinspection ResultOfMethodCallIgnored
                marker.delete();
            }
        } catch (IOException | RuntimeException ignored) {
            campaign = "";
        }
        return !multiplayer && "awakening".equals(campaign) ? "q4xbase" : "baseoq4";
    }

    /** Records the trim level for the engine; only stores an atomic, so it is safe on the UI thread. */
    private static native void nativeTrimMemoryLevel(int level);

    @Override
    public void onTrimMemory(int level) {
        // SDL turns every level into the same SDL_EVENT_LOW_MEMORY. Record which one
        // it was first, so the engine can tell a trip to the background
        // (TRIM_MEMORY_UI_HIDDEN) from a process about to be killed.
        if (!mBrokenLibraries) {
            try {
                nativeTrimMemoryLevel(level);
            } catch (UnsatisfiedLinkError missing) {
                Log.w("openQ4", "Engine has no trim-level entry point", missing);
            }
        }
        super.onTrimMemory(level);
    }

    @Override
    protected void onDestroy() {
        try { super.onDestroy(); }
        finally { if (current == this) current = null; StorageSession.INSTANCE.activityDestroyed(this); }
    }

    @Override
    protected void main() {
        try {
            if (!StorageSession.INSTANCE.beginEngine(this)) return;
        } catch (InterruptedException cancelled) {
            Thread.currentThread().interrupt();
            return;
        }
        try { super.main(); }
        finally { StorageSession.INSTANCE.endEngine(this); }
    }

    @TargetApi(30)
    private static void keepOutOfDisplayCutout(ViewGroup layout) {
        // SDL allows the surface under display cutouts on Android 11+. The
        // stock HUD and in-world GUIs still use the complete render target.
        // Keep that target inside the cutout, preserving one coordinate space
        // for rendering, retained UI and SDL input instead of clipping controls.
        layout.setBackgroundColor(Color.BLACK);
        layout.setOnApplyWindowInsetsListener((view, insets) -> {
            Insets cutout = insets.getInsets(WindowInsets.Type.displayCutout());
            view.setPadding(cutout.left, cutout.top, cutout.right, cutout.bottom);
            // Children, including SDL's surface and text input, receive the
            // remaining system/IME insets relative to this padded content.
            return insets.inset(cutout);
        });
        layout.requestApplyInsets();
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        if (isFinishing()) return;
        if (mBrokenLibraries || !mActivityCreated) {
            // There is no native UI to navigate after a failed SDL load.
            // SDL's default handler calls JNI, so do not enter it here.
            finish();
            return;
        }
        // Gesture navigation reaches this callback without a hardware key.
        // Use the same SDL Back event as a physical button: the engine routes
        // it through its current menu, gameplay pause or fatal-error console.
        SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_BACK);
        SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_BACK);
    }

    /** The Meta Quest flavor (Gradle -Popenq4Quest=true) carries the openq4-headset asset. */
    static boolean headsetBuild(AssetManager assets) {
        try (InputStream marker = assets.open("openq4-headset")) {
            return true;
        } catch (IOException absent) {
            return false;
        }
    }

    private volatile Boolean headsetBuild;

    boolean isHeadsetBuild() {
        if (headsetBuild == null) headsetBuild = headsetBuild(getAssets());
        return headsetBuild;
    }

    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL3", "quake4" };
    }

    @Override
    protected String[] getArguments() {
        // SDL invokes this on SDLThread, so first-run asset extraction does not
        // block the Android UI thread or alter input owned by the Activity.
        try {
            SharedPreferences prefs = getSharedPreferences("setup", MODE_PRIVATE);
            StorageVolumes.Selection storage = resolveStorage(prefs);
            if (storage.unavailable || storage.retailRoot == null || storage.packageRoot == null || storage.saveRoot == null) {
                throw new IOException("Selected storage volume is unavailable");
            }
            File retailRoot = storage.retailRoot;
            File saveRoot = storage.saveRoot;
            File cacheRoot = storage.cacheRoot != null ? storage.cacheRoot : getCacheDir();
            requireDirectory(saveRoot);
            if (cacheRoot != null) requireDirectory(cacheRoot);
            // Early native fatal diagnostics run before fs_savepath is parsed.
            Os.setenv("OPENQ4_SAVE_ROOT", saveRoot.getAbsolutePath(), true);
            if (cacheRoot != null) {
                Os.setenv("OPENQ4_ANDROID_CACHE_ROOT", cacheRoot.getAbsolutePath(), true);
            }
            String directTree = prefs.getString(SafPk4Mount.PREF_DIRECT_TREE, "");
            boolean directSaf = directTree != null && !directTree.isEmpty();
            if (!directSaf) {
                requireDirectory(new File(retailRoot, "q4base"));
                Os.setenv(SafPk4Mount.ENV_SAF_PK4_FDS, "", true);
            }
            File contentRoot = extractPackage(storage.packageRoot);
            Os.setenv("OPENQ4_NATIVE_LIBS", getApplicationInfo().nativeLibraryDir, true);
            Os.setenv("OPENQ4_CONTENT_ROOT", contentRoot.getAbsolutePath(), true);
            if (directSaf) {
                try (SafPk4Mount.OpenMount mount = SafPk4Mount.openForEngine(getContentResolver(), Uri.parse(directTree))) {
                    Os.setenv(SafPk4Mount.ENV_SAF_PK4_FDS, mount.envValue, true);
                    mount.markHandedOff();
                }
            }
            boolean multiplayer = getIntent().getBooleanExtra("multiplayer", false);
            List<String> arguments = new ArrayList<>(Arrays.asList(
                "+set", "fs_basepath", retailRoot.getAbsolutePath(),
                "+set", "fs_savepath", saveRoot.getAbsolutePath(),
                "+set", "fs_cachepath", (cacheRoot != null ? cacheRoot : getCacheDir()).getAbsolutePath(),
                "+set", "fs_game", startupGameDir(saveRoot, multiplayer),
                "+set", "si_gameType", multiplayer ? "DM" : "singleplayer",
                "+set", "ui_autoJoin", "0",
                "+set", "r_renderApi", "gles",
                "+set", "r_renderer", "glesd3",
                "+set", "r_fullscreen", "0",
                "+set", "in_tty", "0",
                "+set", "logFile", "2",
                "+set", "logFileName", "logs/openq4.log"
            ));
            if (isHeadsetBuild()) {
                // An immersive headset app: without VR nothing reaches the display,
                // the controllers replace touch input, and no one sees the window.
                arguments.addAll(Arrays.asList(
                    "+set", "vr_enable", "1",
                    "+set", "in_touchControls", "0",
                    "+set", "vr_mirror", "0"));
            }
            String language = SetupLanguage.engine(getIntent().getStringExtra("setup_language"));
            if (language != null) {
                arguments.addAll(Arrays.asList("+set", "sys_lang", language));
                LauncherActivity.languageApplied(getIntent().getStringExtra("setup_language"));
            }
            return arguments.toArray(new String[0]);
        } catch (IOException | ErrnoException error) {
            // SDL/logcat retains the actionable cause; never run with partial
            // package data or fall back to an unintended writable directory.
            throw new IllegalStateException("Could not prepare openQ4 storage", error);
        }
    }

    private StorageVolumes.Selection resolveStorage(SharedPreferences prefs) {
        File[] externalFiles = null;
        File[] externalCaches = null;
        try {
            externalFiles = getExternalFilesDirs(null);
        } catch (NoSuchMethodError | RuntimeException ignored) {}
        if (externalFiles == null || externalFiles.length == 0) {
            File single = getExternalFilesDir(null);
            if (single == null) {
                return StorageVolumes.select(prefs.getString(StorageVolumes.PREF_VOLUME, StorageVolumes.ID_PRIMARY),
                    java.util.Collections.emptyList(), getFilesDir(), getCacheDir());
            }
            List<StorageVolumes.Volume> singleList = java.util.Collections.singletonList(
                new StorageVolumes.Volume(StorageVolumes.ID_PRIMARY, single, getCacheDir(), false, -1));
            return StorageVolumes.select(prefs.getString(StorageVolumes.PREF_VOLUME, StorageVolumes.ID_PRIMARY),
                singleList, getFilesDir(), getCacheDir());
        }
        try {
            externalCaches = getExternalCacheDirs();
        } catch (NoSuchMethodError | RuntimeException ignored) {}
        return StorageVolumes.resolve(externalFiles, externalCaches, getFilesDir(), getCacheDir(), prefs);
    }

    private static void requireDirectory(File directory) throws IOException {
        if (!directory.isDirectory() && !directory.mkdirs()) {
            throw new IOException("Cannot create directory: " + directory);
        }
    }

    private File extractPackage() throws IOException, ErrnoException {
        return extractPackage(getFilesDir());
    }

    private File extractPackage(File packageRoot) throws IOException, ErrnoException {
        return PackageStorage.extract(getAssets(), packageRoot);
    }
}
