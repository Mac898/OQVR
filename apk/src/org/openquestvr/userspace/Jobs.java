// SPDX-License-Identifier: GPL-3.0-or-later
//
// One job at a time that changes something as root: a launch, its clean-up, a report (it loads the log reader), a
// volume or add-on run, the delete of the storage. The holder is the app's process, not a screen, so it holds across
// a screen that Android makes anew. A job that finds another one running is refused with that job's name; nothing
// waits. Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.util.concurrent.atomic.AtomicReference;

final class Jobs {
    private static final AtomicReference<String> RUNNING = new AtomicReference<String>();

    private Jobs() {
    }

    // Starts WHAT ("a launch"): null when it may run (end() must follow), else the name of the one that runs.
    static String begin(String what) {
        while (!RUNNING.compareAndSet(null, what)) {
            String now = RUNNING.get();
            if (now != null) {
                return now;
            }
        }
        return null;
    }

    static void end() {
        RUNNING.set(null);
    }

    // The running job's name, or null.
    static String running() {
        return RUNNING.get();
    }

    // Why a job was refused, in words.
    static String busy(String running) {
        return running + " is running; try again when it ends";
    }
}
