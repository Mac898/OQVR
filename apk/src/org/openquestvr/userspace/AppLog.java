// SPDX-License-Identifier: GPL-3.0-or-later
//
// The app's status lines and the last launch's state, kept in its private storage (files/report/) so they survive
// the jump and go into the report after the return. Each line is written and synced before the next step runs (the
// launch's last lines are written right before the loader freezes Android). Bounded: past MAX bytes the older half
// is dropped. The status lines never hold a secret (the app never prints one); the report redacts them anyway.
package org.openquestvr.userspace;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.Charset;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;
import java.util.Map;
import java.util.TreeMap;

final class AppLog {
    static final String DIR = "report";
    static final String STATUS = "app-status.log";
    static final String STATE = "launch-state.txt";
    static final int MAX = 256 * 1024;
    private static final Object LOCK = new Object();
    private static final Charset UTF8 = Charset.forName("UTF-8");

    private AppLog() {
    }

    static File dir(File filesDir) {
        File d = new File(filesDir, DIR);
        if (!d.isDirectory()) {
            d.mkdirs();
        }
        return d;
    }

    static void line(File filesDir, String line) {
        String stamp = new SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.ROOT).format(new Date());
        synchronized (LOCK) {
            File f = new File(dir(filesDir), STATUS);
            try {
                if (f.length() > MAX) {
                    byte[] all = Report.bytes(f, 2 * MAX);
                    if (all != null) {
                        int from = all.length / 2;
                        while (from < all.length && all[from - 1] != '\n') {
                            from++;
                        }
                        write(f, java.util.Arrays.copyOfRange(all, from, all.length), false);
                    } else {
                        f.delete();
                    }
                }
                write(f, (stamp + "  " + line + "\n").getBytes(UTF8), true);
            } catch (IOException e) {
                // The status area still has the line; the log is best effort.
            }
        }
    }

    // The last launch's facts (key value), replacing the previous launch's.
    static void state(File filesDir, Map<String, String> facts, String phase) {
        StringBuilder b = new StringBuilder();
        b.append("phase ").append(phase).append('\n');
        b.append("time ").append(new SimpleDateFormat("yyyy-MM-dd HH:mm:ss Z", Locale.ROOT).format(new Date()))
                .append('\n');
        for (Map.Entry<String, String> e : new TreeMap<String, String>(facts).entrySet()) {
            b.append(e.getKey()).append(' ').append(e.getValue()).append('\n');
        }
        synchronized (LOCK) {
            try {
                write(new File(dir(filesDir), STATE), b.toString().getBytes(UTF8), false);
            } catch (IOException e) {
                // best effort, as above
            }
        }
    }

    private static void write(File f, byte[] b, boolean append) throws IOException {
        FileOutputStream o = new FileOutputStream(f, append);
        try {
            f.setReadable(false, false);
            f.setReadable(true, true);
            o.write(b);
            o.getFD().sync();
        } finally {
            o.close();
        }
    }
}
