// SPDX-License-Identifier: GPL-3.0-or-later
//
// The SteamVR import on a PC, the app's own code on a downloaded image (or a test's):
//   java -cp CLASSES org.openquestvr.userspace.SteamVrImportRun IMAGE WORK [room=BYTES] [cancel=PERCENTS]
//       [again=FILE] [noseek]
// WORK is an existing, empty directory; it then holds steamvr.sqfs. room: what may be written (default: what is free);
// cancel: stop as the user would at the N-th progress report; again: what the second and later openings give, a file
// that changed meanwhile; noseek: a source that can only be read. Prints the result as KEY VALUE lines; exit 2 with the
// reason when the import stops.
package org.openquestvr.userspace;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;

public class SteamVrImportRun {
    public static void main(final String[] a) throws Exception {
        final File work = new File(a[1]);
        long room = -1;
        int cancel = -1;
        String second = a[0];
        boolean pipe = false;
        for (int i = 2; i < a.length; i++) {
            if (a[i].startsWith("room=")) {
                room = Long.parseLong(a[i].substring(5));
            } else if (a[i].startsWith("again=")) {
                second = a[i].substring(6);
            } else if (a[i].equals("noseek")) {
                pipe = true;
            } else {
                cancel = Integer.parseInt(a[i].substring("cancel=".length()));
            }
        }
        final long most = room;
        final int stopAt = cancel;
        final String again = second;
        final boolean noSeek = pipe;
        final StringBuilder percents = new StringBuilder();
        final long t0 = System.nanoTime();
        SteamVrImport.Host host = new SteamVrImport.Host() {
            private int reports;
            private String step = "";

            @Override
            public void progress(String text) {
                reports++;
                String s = text.split(",")[0];
                if (text.endsWith(" %")) {
                    percents.append(s.charAt(5)).append(':').append(text.substring(s.length() + 2, text.length() - 2))
                            .append(' ');
                }
                if (!s.equals(step)) {
                    step = s;
                    System.out.println("at " + (System.nanoTime() - t0) / 1000000 + " ms: " + s);
                }
            }

            @Override
            public boolean cancelled() {
                return stopAt >= 0 && reports >= stopAt;
            }

            @Override
            public long room() {
                return most >= 0 ? most : work.getUsableSpace();
            }
        };
        try {
            SteamVrImport.Result r = new SteamVrImport(new SteamVrImport.Source() {
                private int opened;

                @Override
                public InputStream open() throws IOException {
                    return new FileInputStream(opened++ == 0 ? a[0] : again) {
                        @Override
                        public long skip(long n) throws IOException {
                            if (noSeek) {
                                throw new IOException("Illegal seek");
                            }
                            return super.skip(n);
                        }
                    };
                }
            }, work, host, Math.max(1, Math.min(6, Runtime.getRuntime().availableProcessors() - 2))).run();
            System.out.println("ms " + (System.nanoTime() - t0) / 1000000);
            System.out.println("sha256 " + r.sha256);
            System.out.println("version " + r.version);
            System.out.println("files " + r.files);
            System.out.println("bytes " + r.bytes);
            System.out.println("scratch " + r.scratch);
            System.out.println("unknown " + r.unknownLibs);
            System.out.println("percents " + percents);
        } catch (IOException e) {
            System.out.println("STOP " + e.getClass().getSimpleName() + ": " + Bytes.why(e));
            System.exit(2);
        }
    }
}
