// SPDX-License-Identifier: GPL-3.0-or-later
//
// A stop of the launch: STEP (launch.sh's step, or the app's own: password, volume, cleanup, busy, space, timeout,
// unfinished, app) and why. SelfCheck.refusal has the screen's title and what to do for each.
package org.openquestvr.userspace;

final class Stop extends Exception {
    private static final long serialVersionUID = 1;
    final String step;

    Stop(String step, String why) {
        super(why);
        this.step = step;
    }

    // The stop for a failure of the app's own part.
    static Stop of(Exception e) {
        if (e instanceof Stop) {
            return (Stop) e;
        }
        return new Stop(e instanceof Su.NoSuException ? "root" : e instanceof Su.TimeoutException ? "timeout"
                : Bytes.full(e) ? "space" : "app", Bytes.why(e));
    }

    // This stop, and that the clean-up after it failed too (UNDONE, null when it did not).
    Stop and(String undone) {
        return undone == null ? this : new Stop(step, getMessage() + "; and the clean-up did not finish: " + undone);
    }
}
