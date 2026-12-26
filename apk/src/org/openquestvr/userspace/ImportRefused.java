// SPDX-License-Identifier: GPL-3.0-or-later
//
// An image the SteamVR import does not take: the message says what was expected and what was found.
package org.openquestvr.userspace;

import java.io.IOException;

final class ImportRefused extends IOException {
    private static final long serialVersionUID = 1;

    ImportRefused(String why) {
        super(why);
    }

    // A name out of the image, safe to show: printable ASCII, not too long.
    static String shown(String name) {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < name.length() && i < 120; i++) {
            char c = name.charAt(i);
            b.append(c >= 32 && c < 127 ? c : '?');
        }
        return name.length() > 120 ? b.append("...").toString() : b.toString();
    }
}
