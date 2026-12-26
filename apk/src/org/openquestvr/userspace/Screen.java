// SPDX-License-Identifier: GPL-3.0-or-later
//
// The way from background jobs to the screen. Android may destroy the activity and make a new one while a job runs (a
// changed setting of the system, the app closed and opened again), so a job never holds an activity: it says its lines
// and posts its results here, and they go to the activity that is there then. A status line is kept for the next
// activity (StatusLines), a dialog waits for it, other view changes are dropped (a new activity reads the state
// itself).
package org.openquestvr.userspace;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;

import java.io.File;
import java.text.SimpleDateFormat;
import java.util.ArrayDeque;
import java.util.Date;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

final class Screen {
    interface Work {
        void run(MainActivity a);
    }

    private static final Handler UI = new Handler(Looper.getMainLooper());
    // The app's log is synced line by line: lines said on the UI thread are written by this thread, in order.
    private static final ExecutorService LOG = Executors.newSingleThreadExecutor();
    // Only the UI thread touches these three.
    private static final StatusLines LINES = new StatusLines(600);
    private static final ArrayDeque<Work> DIALOGS = new ArrayDeque<Work>();
    private static MainActivity current;

    private Screen() {
    }

    // A new activity with its views made (UI thread): it gets the lines so far and the dialogs that waited.
    static void attach(MainActivity a) {
        current = a;
        a.showStatus(LINES.text(), true);
        while (!DIALOGS.isEmpty()) {
            DIALOGS.remove().run(a);
        }
    }

    static void detach(MainActivity a) {
        if (current == a) {
            current = null;
        }
    }

    // A view change, from any thread; dropped when no activity is there.
    static void post(final Work w) {
        UI.post(new Runnable() {
            @Override
            public void run() {
                if (current != null) {
                    w.run(current);
                }
            }
        });
    }

    // A dialog, from any thread; it waits for the next activity when none can show it now.
    static void dialog(final Work w) {
        UI.post(new Runnable() {
            @Override
            public void run() {
                if (current != null && !current.isFinishing()) {
                    w.run(current);
                } else {
                    DIALOGS.add(w);
                }
            }
        });
    }

    // A dialog that only tells: what stopped, and what to do.
    static void refusal(final String title, final String text) {
        dialog(new Work() {
            @Override
            public void run(MainActivity a) {
                a.tell(title, text);
            }
        });
    }

    // One line in the live status area and in the app's log, from any thread. A background job's line is on the
    // storage when this returns (a launch's last lines must be there before the jump).
    static void say(Context ctx, final String line) {
        final File files = ctx.getFilesDir();
        if (Looper.myLooper() == Looper.getMainLooper()) {
            LOG.execute(new Runnable() {
                @Override
                public void run() {
                    AppLog.line(files, line);
                }
            });
        } else {
            AppLog.line(files, line);
        }
        show(line);
    }

    // One line in the live status area only (never in the app's log, so never in a report), from any thread.
    static void show(String line) {
        final String stamped = new SimpleDateFormat("HH:mm:ss", Locale.ROOT).format(new Date()) + "  " + line;
        UI.post(new Runnable() {
            @Override
            public void run() {
                boolean anew = LINES.add(stamped);
                if (current != null) {
                    current.showStatus(anew ? LINES.text() : stamped + "\n", anew);
                }
            }
        });
    }

    static Say sayer(final Context ctx) {
        return new Say() {
            @Override
            public void say(String line) {
                Screen.say(ctx, line);
            }
        };
    }

    // A job off the UI thread. A bug in it ends the job with a line, not the app: a launch or a create may be running.
    static void background(final Context ctx, final String what, final Runnable job) {
        new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    job.run();
                } catch (RuntimeException e) {
                    say(ctx, "STOP " + what + ": an error in the app: " + e);
                }
            }
        }, what).start();
    }
}
