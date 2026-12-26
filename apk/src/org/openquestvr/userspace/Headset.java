// SPDX-License-Identifier: GPL-3.0-or-later
//
// This headset's Quest OS build and kernel against the lists the APK carries (Versions), for the screen, the
// self-check, the launch and the report. A list or file that cannot be read counts as empty: Versions then says that
// the build is not known, which is a warning and never a stop.
package org.openquestvr.userspace;

import android.content.Context;
import android.os.Build;

import java.io.FileInputStream;
import java.io.IOException;

final class Headset {
    static final String VERSIONS = "oqvr/versions.json";
    // The loader map for the app's own version check (the root script reads loaders.txt, the same map in lines).
    private static final String LOADER_MAP = "oqvr/boot/loaders.json";

    final String kernel = System.getProperty("os.version", "");
    // The sha256 of /proc/version, "" when Android does not let the app read it.
    final String procVersionSha;
    private final String versions;
    private final String loaders;

    Headset(Context ctx) {
        String sha;
        try {
            sha = Bytes.sha256(Bytes.read(new FileInputStream("/proc/version"), 4096));
        } catch (IOException e) {
            sha = "";
        }
        procVersionSha = sha;
        versions = asset(ctx, VERSIONS);
        loaders = asset(ctx, LOADER_MAP);
    }

    private static String asset(Context ctx, String name) {
        try {
            return new String(Bytes.read(ctx.getAssets().open(name), 1 << 20), "UTF-8");
        } catch (IOException e) {
            return "";
        }
    }

    // The build: {kind, line}.
    String[] build() {
        return Versions.classify(versions, Build.FINGERPRINT, Build.VERSION.INCREMENTAL, kernel, procVersionSha);
    }

    String buildLine() {
        return Versions.check(versions, Build.FINGERPRINT, Build.VERSION.INCREMENTAL, kernel, procVersionSha);
    }

    // Whether the APK carries a loader for this kernel, in a line.
    String loaderLine() {
        return Versions.loader(loaders, kernel, procVersionSha);
    }

    // The syncboss MCU's beacon command form for this build: {the setting for Linux, why}.
    String[] beacon() {
        return Versions.beacon(versions, Build.VERSION.INCREMENTAL);
    }
}
