// SPDX-License-Identifier: GPL-3.0-or-later
//
// Where a job's lines for the user go: the status area and the app's log (Screen), the log alone (BootReceiver), or a
// test's list.
package org.openquestvr.userspace;

interface Say {
    void say(String line);
}
