// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Android version against the pre-approved list shipped in the APK (assets/oqvr/versions.json). A headset matches
// a row by its kernel (uname -r, and the sha256 of /proc/version when the row gives one) or by its build fingerprint.
// Never a stop: an unlisted version gets the list's own warning text. Uses org.json (Android's; on the JDK the tests
// give their own).
package org.openquestvr.userspace;

import org.json.JSONArray;
import org.json.JSONObject;

final class Versions {
    static final String FALLBACK = "Untested Android version: the kexec loader has not been checked against this "
            + "kernel; a launch may fail at the jump.";

    private Versions() {
    }

    // The status line: "version: pre-approved (...)" or "WARNING <the untested text>".
    static String check(String json, String fingerprint, String kernel, String procVersionSha) {
        try {
            JSONObject v = new JSONObject(json);
            JSONArray rows = v.optJSONArray("approved");
            for (int i = 0; rows != null && i < rows.length(); i++) {
                JSONObject r = rows.getJSONObject(i);
                String fp = r.optString("fingerprint", "");
                String rel = r.optString("kernel_release", "");
                String vsha = r.optString("kernel_version_sha256", "");
                boolean kernelMatch = !rel.isEmpty() && rel.equals(kernel)
                        && (vsha.isEmpty() || vsha.equals(procVersionSha));
                if ((!fp.isEmpty() && fp.equals(fingerprint)) || kernelMatch) {
                    return "version: pre-approved (" + r.optString("status", "listed") + ", loader "
                            + r.optString("loader", "default") + "; matched by "
                            + (fp.equals(fingerprint) ? "build fingerprint" : "kernel") + ")";
                }
            }
            return "WARNING " + v.optString("untested_warning", FALLBACK);
        } catch (Exception e) {
            return "WARNING the pre-approved versions list could not be read (" + e.getClass().getSimpleName()
                    + "): treat this version as untested";
        }
    }
}
