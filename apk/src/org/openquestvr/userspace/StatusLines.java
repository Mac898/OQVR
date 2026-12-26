// SPDX-License-Identifier: GPL-3.0-or-later
//
// The live status area's text: the last lines the app said, kept by the process so a screen made anew shows them
// again, and bounded so a long session does not slow the text view down (the app's log, AppLog, keeps more). Not
// synchronized: only the UI thread uses it. Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.util.ArrayDeque;

final class StatusLines {
    private final int max;
    private final ArrayDeque<String> lines = new ArrayDeque<String>();

    StatusLines(int max) {
        this.max = max;
    }

    // Adds a line. Returns whether older lines went, so that the whole text has to be shown again; a quarter goes at
    // a time, which keeps that rare.
    boolean add(String line) {
        lines.add(line);
        if (lines.size() <= max) {
            return false;
        }
        for (int i = 0; i < Math.max(1, max / 4); i++) {
            lines.remove();
        }
        return true;
    }

    String text() {
        StringBuilder b = new StringBuilder();
        for (String l : lines) {
            b.append(l).append('\n');
        }
        return b.toString();
    }
}
