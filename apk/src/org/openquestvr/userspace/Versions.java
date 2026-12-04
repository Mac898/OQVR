// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Quest OS build against the lists shipped in the APK, for the user's information only (never a stop):
//   - assets/oqvr/versions.json: the tested builds (matched by fingerprint, or by the kernel: uname -r and, when the
//     row gives one, the sha256 of /proc/version), then the known releases by the first 7 digits of the build's
//     incremental (unverified: a loader may work but nobody has run it there; unsupported: the kernel is too old for
//     the loader). Anything else gets the list's own "not supported yet, report it" text.
//   - assets/oqvr/boot/loaders.json: whether the APK carries a kexec loader for this kernel (by uname -r, as the root
//     script picks it). The release never chooses the loader: the root script picks by uname -r and the loader's
//     self-check decides.
// Root is not judged here: the app's su check says whether root through Magisk is there.
// Uses org.json (Android's; on the JDK the tests give their own).
package org.openquestvr.userspace;

import java.util.regex.Pattern;

import org.json.JSONArray;
import org.json.JSONObject;

final class Versions {
    static final String FALLBACK = "This Quest OS build is not supported yet: report it on Discord (with the app's "
            + "report).";
    static final String UNVERIFIED = "Unverified Quest OS build: nobody has launched Linux from it yet. A loader may "
            + "work; the launch runs its self-check first and stops if it does not pass. You can still launch.";

    private Versions() {
    }

    // The status line: "version: tested (...)" or "WARNING <the list's text>".
    static String check(String json, String fingerprint, String incremental, String kernel, String procVersionSha) {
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
                boolean fpMatch = !fp.isEmpty() && fp.equals(fingerprint);
                if (fpMatch || kernelMatch) {
                    String st = r.optString("status", "tested");
                    String how = fpMatch ? "build fingerprint" : "kernel";
                    if (st.equals("tested") || st.equals("verified")) {
                        return "version: " + st + " (" + r.optString("name", "listed build") + "; matched by " + how
                                + ")";
                    }
                    return "WARNING " + r.optString("name", "this build") + ": "
                            + v.optString("unverified_warning", UNVERIFIED);
                }
            }
            JSONObject rel = release(v.optJSONArray("releases"), incremental);
            if (rel != null) {
                String name = "Quest OS " + rel.optString("name", "?") + " (build " + incremental + ")";
                if (rel.optString("status", "").equals("unsupported")) {
                    return "WARNING " + name + ": " + v.optString("unsupported_warning", FALLBACK);
                }
                return "WARNING " + name + ": " + v.optString("unverified_warning", UNVERIFIED);
            }
            return "WARNING " + v.optString("untested_warning", FALLBACK);
        } catch (Exception e) {
            return "WARNING the versions list could not be read (" + e.getClass().getSimpleName()
                    + "): treat this build as unverified";
        }
    }

    // The release row whose 7-digit incremental prefix (or prefix range) this build's incremental starts with.
    static JSONObject release(JSONArray rows, String incremental) throws Exception {
        if (rows == null || incremental == null || incremental.length() < 7) {
            return null;
        }
        String p = incremental.substring(0, 7);
        if (!p.matches("[0-9]{7}")) {
            return null;
        }
        for (int i = 0; i < rows.length(); i++) {
            JSONObject r = rows.getJSONObject(i);
            String one = r.optString("incremental_prefix", "");
            String lo = r.optString("incremental_min", "");
            String hi = r.optString("incremental_max", "");
            if (p.equals(one) || (lo.length() == 7 && hi.length() == 7 && p.compareTo(lo) >= 0 && p.compareTo(hi) <= 0)) {
                return r;
            }
        }
        return null;
    }

    // The loader line: which of the APK's loaders the root script would try on this kernel, first to last.
    static String loader(String loadersJson, String kernel, String procVersionSha) {
        if (loadersJson == null || loadersJson.isEmpty()) {
            return "loader: this APK carries no boot files (it cannot launch)";
        }
        try {
            JSONObject m = new JSONObject(loadersJson);
            JSONArray k = m.optJSONArray("kernels");
            StringBuilder groups = new StringBuilder();
            for (int i = 0; k != null && i < k.length(); i++) {
                JSONObject r = k.getJSONObject(i);
                String vsha = r.optString("kernel_version_sha256", "");
                String g = r.optString("group", "");
                if (glob(r.optString("release", ""), kernel) && (vsha.isEmpty() || vsha.equals(procVersionSha))
                        && (" " + groups + " ").indexOf(" " + g + " ") < 0) {
                    groups.append(groups.length() == 0 ? "" : " ").append(g);
                }
            }
            if (groups.length() == 0) {
                return "WARNING loader: no loader in this app is for kernel " + kernel + ", so the launch will stop "
                        + "before it changes anything. " + FALLBACK;
            }
            return "loader: " + groups + " for kernel " + kernel + " (the launch runs its self-check first)";
        } catch (Exception e) {
            return "WARNING loader: the loader map could not be read (" + e.getClass().getSimpleName() + ")";
        }
    }

    // A uname -r pattern: `*` matches any run of characters, everything else itself.
    static boolean glob(String pattern, String s) {
        if (pattern.isEmpty() || s == null) {
            return false;
        }
        StringBuilder re = new StringBuilder();
        for (String part : pattern.split("\\*", -1)) {
            if (re.length() > 0) {
                re.append(".*");
            }
            re.append(Pattern.quote(part));
        }
        return Pattern.matches(re.toString(), s);
    }
}
