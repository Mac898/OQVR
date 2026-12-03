// SPDX-License-Identifier: GPL-3.0-or-later
//
// The userdata handoff's manifest (format qkx-apk-manifest, version 1), made on the headset from the installed APK:
// its size and sha256, the signer, and each assets/qkx/ image with its offset, length and sha256. The loader copies
// it verbatim into the handoff's metadata region and oqvr-bringup reads the image entry from there. The text is
// laid out exactly as apk/check_apk.py writes it on the build host (json.dump, indent 1), so the two can be compared
// byte for byte.
package org.openquestvr.userspace;

import java.util.List;

final class LaunchManifest {
    static final class Entry {
        final String name;
        final long offset, length;
        final String sha256;

        Entry(String name, long offset, long length, String sha256) {
            this.name = name;
            this.offset = offset;
            this.length = length;
            this.sha256 = sha256;
        }
    }

    private LaunchManifest() {
    }

    static String json(String pkg, long versionCode, String versionName, String signerSha256, long apkSize,
            String apkSha256, List<Entry> payloads) {
        StringBuilder s = new StringBuilder();
        s.append("{\n \"format\": \"qkx-apk-manifest\",\n \"version\": 1,\n");
        s.append(" \"package\": ").append(str(pkg)).append(",\n");
        s.append(" \"versionCode\": ").append(versionCode).append(",\n");
        s.append(" \"versionName\": ").append(str(versionName)).append(",\n");
        s.append(" \"signer_cert_sha256\": ").append(str(signerSha256.trim().toLowerCase(java.util.Locale.ROOT)))
                .append(",\n");
        s.append(" \"block_size\": 4096,\n \"apks\": [\n  {\n   \"name\": \"base.apk\",\n");
        s.append("   \"size\": ").append(apkSize).append(",\n");
        s.append("   \"sha256\": ").append(str(apkSha256)).append(",\n");
        s.append("   \"entries\": [");
        for (int i = 0; i < payloads.size(); i++) {
            Entry e = payloads.get(i);
            s.append(i == 0 ? "\n" : ",\n");
            s.append("    {\n");
            s.append("     \"name\": ").append(str(e.name)).append(",\n");
            s.append("     \"role\": \"payload\",\n");
            s.append("     \"fs_type\": ").append(str(e.name.endsWith(".sqfs") ? "squashfs" : "raw")).append(",\n");
            s.append("     \"offset\": ").append(e.offset).append(",\n");
            s.append("     \"length\": ").append(e.length).append(",\n");
            s.append("     \"sha256\": ").append(str(e.sha256)).append("\n");
            s.append("    }");
        }
        s.append(payloads.isEmpty() ? "]\n" : "\n   ]\n");
        s.append("  }\n ]\n}\n");
        return s.toString();
    }

    // A JSON string as Python's json.dump writes it (ensure_ascii).
    static String str(String v) {
        StringBuilder s = new StringBuilder("\"");
        for (int i = 0; i < v.length(); i++) {
            char c = v.charAt(i);
            switch (c) {
            case '"':
                s.append("\\\"");
                break;
            case '\\':
                s.append("\\\\");
                break;
            case '\n':
                s.append("\\n");
                break;
            case '\r':
                s.append("\\r");
                break;
            case '\t':
                s.append("\\t");
                break;
            case '\b':
                s.append("\\b");
                break;
            case '\f':
                s.append("\\f");
                break;
            default:
                if (c < 0x20 || c > 0x7e) {
                    s.append(String.format(java.util.Locale.ROOT, "\\u%04x", (int) c));
                } else {
                    s.append(c);
                }
            }
        }
        return s.append('"').toString();
    }
}
