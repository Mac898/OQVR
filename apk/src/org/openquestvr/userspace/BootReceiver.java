// SPDX-License-Identifier: GPL-3.0-or-later
//
// At Android's boot: if a launch was armed before it (the return from Linux) and the option "Clean up and make the
// report at boot" is on, the after-return job (AfterReturn) runs once, off the main thread. Otherwise it does
// nothing; the app does the same job when it next opens.
//
// Android gives a receiver a minute and calls the app hung after that, but the job can take longer (the volume's
// check, a root prompt nobody answers). So the receiver reports done in time and the job goes on; if Android ends the
// process then, the job's own notes make the app take it up again.
package org.openquestvr.userspace;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;

public class BootReceiver extends BroadcastReceiver {
    private static final long FINISH_MS = 45000;

    @Override
    public void onReceive(Context context, Intent intent) {
        if (intent == null || !Intent.ACTION_BOOT_COMPLETED.equals(intent.getAction())) {
            return;
        }
        final Context ctx = context.getApplicationContext();
        SharedPreferences prefs = Settings.prefs(ctx);
        if (!AfterReturn.isDue(prefs) || !prefs.getBoolean(AfterReturn.OPT_AT_BOOT, true)) {
            return;
        }
        final PendingResult done = goAsync();
        final Thread job = new Thread(new Runnable() {
            @Override
            public void run() {
                AfterReturn.ifPending(ctx, new Say() {
                    @Override
                    public void say(String line) {
                        AppLog.line(ctx.getFilesDir(), "(at boot) " + line);
                    }
                });
            }
        });
        job.start();
        new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    job.join(FINISH_MS);
                } catch (InterruptedException e) {
                    // done all the same
                }
                done.finish();
            }
        }).start();
    }
}
