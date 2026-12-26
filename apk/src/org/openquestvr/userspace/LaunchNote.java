// SPDX-License-Identifier: GPL-3.0-or-later
//
// The app's note of a launch, kept across the app's own end and a restart: that one is under way, how far it came, that
// it turned Android's Wi-Fi off, and what the report after it needs. It is written before what it names happens, and it
// goes only when launch.sh said that everything is back (LaunchScript). Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.util.HashMap;
import java.util.Map;

final class LaunchNote {
    // Where the note is kept (Settings.store: the app's preferences).
    interface Store {
        boolean flag(String key);

        // The text of KEY, "" when there is none.
        String text(String key);

        // All of VALUES (Boolean or String; null removes the key) at once; true when they are on the storage.
        boolean write(Map<String, Object> values);
    }

    static final String PENDING = "launch_pending";
    static final String WIFI_WAS_ON = "launch_wifi_was_on";
    // The sha256 of the launch's staged marker_read.ko, for after.sh's read of Linux's log.
    static final String READER = "launch_reader_sha";
    // The tag of the last launch that reached the prepare step (launch_id in the user's settings, 32 hex digits made
    // anew for every launch). The init writes it into Linux's log (OQVR-BOOT-ID ... launch=TAG), so the report after
    // the return tells this launch's log from an earlier session's the bootloader put back. Kept until the next one.
    static final String ID = "launch_id";
    // How far the launch came: PREPARE, or JUMP from just before the jump step on; PREPARE again once that step said
    // that it stopped.
    static final String PHASE = "launch_phase";
    static final String PREPARE = "prepare";
    static final String JUMP = "jump";
    // The tag of the launch whose report was made while its clean-up had not finished.
    static final String REPORTED = "launch_reported";

    private final Store store;

    LaunchNote(Store store) {
        this.store = store;
    }

    boolean pending() {
        return store.flag(PENDING);
    }

    // Before the prepare step. False when it could not be kept: then nothing may be launched.
    boolean begin(String id) {
        Map<String, Object> v = cleared();
        v.put(PENDING, true);
        v.put(ID, id);
        v.put(PHASE, PREPARE);
        if (store.write(v)) {
            return true;
        }
        store.write(cleared());
        return false;
    }

    // Right before the jump step. False when it could not be kept.
    boolean jumping() {
        return put(PHASE, JUMP);
    }

    // The jump step stopped: Linux did not start, whatever is still to be undone.
    void refused() {
        put(PHASE, PREPARE);
    }

    void wifiWasOn() {
        put(WIFI_WAS_ON, true);
    }

    void reader(String sha) {
        put(READER, sha);
    }

    void reported() {
        put(REPORTED, id());
    }

    // Everything the launch changed is back.
    void done() {
        store.write(cleared());
    }

    boolean isWifiOff() {
        return store.flag(WIFI_WAS_ON);
    }

    String readerSha() {
        return store.text(READER);
    }

    String id() {
        return store.text(ID);
    }

    // The launch ended before its jump step: Linux never ran. (A note without a phase is an older version's: unknown.)
    boolean neverJumped() {
        return PREPARE.equals(store.text(PHASE));
    }

    boolean isReported() {
        return !id().isEmpty() && id().equals(store.text(REPORTED));
    }

    private boolean put(String key, Object value) {
        Map<String, Object> v = new HashMap<String, Object>();
        v.put(key, value);
        return store.write(v);
    }

    private static Map<String, Object> cleared() {
        Map<String, Object> v = new HashMap<String, Object>();
        v.put(PENDING, false);
        v.put(WIFI_WAS_ON, false);
        v.put(READER, null);
        v.put(PHASE, null);
        v.put(REPORTED, null);
        return v;
    }
}
