// SPDX-License-Identifier: GPL-3.0-or-later
package com.darkmatter.openq4;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.Context;
import android.content.Intent;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.os.SystemClock;
import java.util.List;

/**
 * Lives in the ":restart" process. Setup asks the game to quit; the engine ends its process, taking setup
 * with it, so this helper waits for that process to be gone (killing it after a grace period) and then
 * starts setup again in a fresh process, from a foreground Activity so Android allows the start.
 */
public final class RestartActivity extends Activity {
    static final String EXTRA_PID = "pid", EXTRA_NEXT = "next";
    private static final long GRACE_MS = 15000, GIVE_UP_MS = 30000, POLL_MS = 200;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private int pid;
    private Intent next;
    private long started;
    private boolean killed;

    private final Runnable poll = new Runnable() {
        @Override public void run() {
            long waited = SystemClock.elapsedRealtime() - started;
            boolean alive = alive(pid);
            if (alive && waited > GRACE_MS && !killed) { killed = true; Process.killProcess(pid); }
            if (alive && waited < GIVE_UP_MS) { ui.postDelayed(this, POLL_MS); return; }
            startActivity(next.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP));
            finish();
            ui.postDelayed(() -> Process.killProcess(Process.myPid()), 1500);
        }
    };

    @SuppressWarnings("deprecation")
    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        pid = getIntent().getIntExtra(EXTRA_PID, 0);
        next = getIntent().getParcelableExtra(EXTRA_NEXT);
        if (pid <= 0 || next == null || pid == Process.myPid()) { finish(); return; }
        started = SystemClock.elapsedRealtime();
        ui.post(poll);
    }

    private boolean alive(int target) {
        ActivityManager manager = (ActivityManager) getSystemService(Context.ACTIVITY_SERVICE);
        List<ActivityManager.RunningAppProcessInfo> processes = manager == null ? null : manager.getRunningAppProcesses();
        if (processes == null) return false;
        for (ActivityManager.RunningAppProcessInfo info : processes) if (info.pid == target) return true;
        return false;
    }

    @Override public void onBackPressed() { /* Setup returns by itself in a moment. */ }
}
