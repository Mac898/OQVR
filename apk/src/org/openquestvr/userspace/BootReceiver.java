// SPDX-License-Identifier: GPL-3.0-or-later
//
// At Android's boot: if a launch was armed before it (the return from Linux) and the option "Clean up and make the
// report at boot" is on, the after-return job (AfterReturn) runs once, off the main thread. Otherwise it does
// nothing; the app does the same job when it next opens.
package org.openquestvr.userspace;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;

public class BootReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context context, Intent intent) {
        if (intent == null || !Intent.ACTION_BOOT_COMPLETED.equals(intent.getAction())) {
            return;
        }
        final Context ctx = context.getApplicationContext();
        SharedPreferences prefs = ctx.getSharedPreferences(MainActivity.PREFS, Context.MODE_PRIVATE);
        if (!prefs.getBoolean(Launcher.PREF_PENDING, false) || !prefs.getBoolean(AfterReturn.OPT_AT_BOOT, true)) {
            return;
        }
        final PendingResult done = goAsync();
        new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    AfterReturn.ifPending(ctx, new Launcher.Say() {
                        @Override
                        public void say(String line) {
                            AppLog.line(ctx.getFilesDir(), "(at boot) " + line);
                        }
                    });
                } finally {
                    done.finish();
                }
            }
        }).start();
    }
}
