// SPDX-License-Identifier: GPL-3.0-or-later
//
// The user's optics file (schema oqvr-optics-1), checked before it is kept.
package org.openquestvr.userspace;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.IOException;
import java.nio.charset.Charset;

final class Optics {
    static final String FILE = "optics.json";
    static final int MAX = 65536;

    private Optics() {
    }

    // Refuses what is not an optics file, in words of its own: the parser's quote the file, any file the user may have
    // picked by mistake, and the reason goes into the app's log and so into reports.
    static void check(byte[] b) throws IOException {
        String schema;
        try {
            schema = new JSONObject(new String(b, Charset.forName("UTF-8"))).optString("schema", "");
        } catch (JSONException e) {
            schema = "";
        }
        if (!schema.equals("oqvr-optics-1")) {
            throw new IOException("not an optics file (schema oqvr-optics-1)");
        }
    }
}
