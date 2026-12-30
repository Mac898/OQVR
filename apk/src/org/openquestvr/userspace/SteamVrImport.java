// SPDX-License-Identifier: GPL-3.0-or-later
//
// SteamVR out of the Steam Frame image the user downloaded from Valve, as the squashfs image the add-on takes. It runs
// as the app, without root, and nothing of the image is ever run or mounted:
//   1. the download is read from its start to the end of the partition rootfs-A (DiskImage, Bzip2), and the
//      filesystem's tree blocks are kept (Btrfs);
//   2. the trees give the files to take (SteamVrFiles) and where their data is; that data is kept, each sector
//      against its checksum. Of a bzip2 only the blocks that have it are unpacked again; a tar.gz is read a second
//      time (either once more only for a library in an unusual folder);
//   3. the files are packed (Squashfs).
// The kept blocks and data are files without a name, so they are gone when the app is; the squashfs is the only file
// with one, in WORK, which the caller empties. Space is checked before each step. Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.io.BufferedInputStream;
import java.io.EOFException;
import java.io.File;
import java.io.FileInputStream;
import java.io.FilterInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Map;
import java.util.zip.ZipException;

final class SteamVrImport {
    static final String IMAGE = "steamvr.sqfs";
    // What must be free before an import starts. The image of September 2026 needs 640 MiB at most at one time; a later
    // one may need more, so each step also checks what it is about to write.
    static final long SPACE = 1L << 30;
    private static final int READINGS_MAX = 4;

    interface Source {
        // The downloaded file from its start.
        InputStream open() throws IOException;
    }

    interface Host {
        void progress(String text);

        boolean cancelled();

        // Bytes that may be written now.
        long room();
    }

    static final class Cancelled extends IOException {
        private static final long serialVersionUID = 1;

        Cancelled() {
            super("cancelled");
        }
    }

    // What was made.
    static final class Result {
        File image;
        String sha256;
        String version;
        int files;
        long bytes;             // the image's size
        long scratch;           // what was kept beside it
        String unknownLibs;     // libraries Linux may not have, or empty
    }

    private final Source source;
    private final File work;
    private final Host host;
    private final int threads;
    private String step;
    private int shown;

    SteamVrImport(Source source, File work, Host host, int threads) {
        this.source = source;
        this.work = work;
        this.host = host;
        this.threads = threads;
    }

    Result run() throws IOException {
        try {
            return make();
        } catch (EOFException e) {
            throw new IOException("the file ends early: the download is not complete. Download it again", e);
        } catch (ZipException e) {
            throw new IOException("the file is damaged (" + Bytes.why(e) + "). Download it again", e);
        } catch (IndexOutOfBoundsException e) {
            throw new IOException("the image is damaged (" + e + ")", e);
        } catch (NegativeArraySizeException e) {
            throw new IOException("the image is damaged (" + e + ")", e);
        }
    }

    private Result make() throws IOException {
        room(SPACE);
        final Btrfs fs = new Btrfs(work);
        Squashfs out = null;
        File image = new File(work, IMAGE);
        boolean done = false;
        try {
            Btrfs.Watch watch = new Btrfs.Watch() {
                @Override
                public void at(long now, long all) throws IOException {
                    percent(now, all);
                }

                @Override
                public void room(long bytes) throws IOException {
                    SteamVrImport.this.room(bytes);
                }
            };
            step("Step 1 of 3: looking through the image");
            DiskImage.Partition whole = DiskImage.open(raw(), threads, watch);
            try {
                fs.readTrees(whole, watch);
            } finally {
                whole.in.close();
            }
            SteamVrFiles files = new SteamVrFiles(fs);
            files.wantAll();
            for (int i = 0; ; i++) {
                if (i == READINGS_MAX) {
                    throw new ImportRefused("The image's libraries lie in too many places");
                }
                step("Step 2 of 3: reading SteamVR" + (i == 0 ? "" : " (once more)"));
                DiskImage.Partition p = whole.again(raw(), threads, fs.missing(), watch);
                try {
                    fs.fetch(p, watch);
                } finally {
                    p.in.close();
                }
                if (files.plan()) {
                    break;
                }
            }
            step("Step 3 of 3: packing");
            long all = files.bytes();
            room(all);
            out = new Squashfs(image);
            long packed = 0;
            for (Map.Entry<String, Btrfs.Inode> e : files.wanted.entrySet()) {
                final Btrfs.Inode n = e.getValue();
                if (n.is(Btrfs.LINK)) {
                    out.link(e.getKey(), fs.link(n));
                    continue;
                }
                final long before = packed;
                final long total = all;
                out.file(e.getKey(), n.mode, n.size, new Squashfs.Content() {
                    @Override
                    public int read(long pos, byte[] b) throws IOException {
                        percent(before + pos, total);
                        return fs.read(n, pos, b, 0, b.length);
                    }
                });
                packed += n.size;
            }
            Result r = new Result();
            r.bytes = out.finish();
            r.image = image;
            r.version = files.version();
            r.files = files.wanted.size();
            r.scratch = fs.scratchBytes();
            r.unknownLibs = files.unknownLibs.isEmpty() ? "" : files.unknownLibs.toString();
            r.sha256 = sha256(image);
            done = true;
            return r;
        } finally {
            fs.close();
            if (out != null && !done) {
                out.close();
            }
            if (!done) {
                image.delete();
            }
        }
    }

    private InputStream raw() throws IOException {
        // The file's own reads stop too when the user cancels: the part before the partition is long.
        return new FilterInputStream(source.open()) {
            @Override
            public int read(byte[] b, int off, int len) throws IOException {
                stopIfCancelled();
                return super.read(b, off, len);
            }
        };
    }

    private void stopIfCancelled() throws IOException {
        if (host.cancelled()) {
            throw new Cancelled();
        }
    }

    private void step(String text) {
        step = text;
        shown = -1;
        host.progress(text);
    }

    private void percent(long now, long all) throws IOException {
        stopIfCancelled();
        int p = all <= 0 ? 0 : (int) (now * 100 / all);
        if (p != shown) {
            shown = p;
            host.progress(step + ", " + p + " %");
        }
    }

    private void room(long bytes) throws IOException {
        long free = host.room();
        if (bytes > free) {
            throw new ImportRefused("Not enough storage: the import needs " + SettingsStore.size(bytes) + ", and "
                    + SettingsStore.size(Math.max(free, 0)) + " can be used");
        }
    }

    private static String sha256(File f) throws IOException {
        try {
            MessageDigest d = MessageDigest.getInstance("SHA-256");
            InputStream in = new BufferedInputStream(new FileInputStream(f), 1 << 16);
            try {
                byte[] b = new byte[1 << 16];
                int n;
                while ((n = in.read(b)) > 0) {
                    d.update(b, 0, n);
                }
            } finally {
                in.close();
            }
            return Bytes.hex(d.digest());
        } catch (NoSuchAlgorithmException e) {
            throw new IllegalStateException(e);        // every Java has it
        }
    }
}
