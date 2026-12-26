// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which files of the image's /opt/steamvr go to Linux: the programs and trees Steam Link needs and the libraries they
// NEED (DT_NEEDED, recursively) that lie beside them. Never taken: the Steam Frame's own drivers, its camera, eye
// tracking and microphone helpers, and anything that programs a microcontroller or a radio; one of those where a
// wanted file should be stops the import. So do a symlink that leaves the SteamVR folder and a special file. A library
// that is not there is Linux's to provide. Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.io.IOException;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.TreeSet;

final class SteamVrFiles {
    private static final String BIN = "bin/linuxarm64";
    private static final String[] PROGRAMS = {BIN + "/vrserver", BIN + "/vrcompositor", BIN + "/vrcompositor-launcher",
        BIN + "/vrcompositor-launcher.sh", BIN + "/vrclient.so", BIN + "/vrcmd", BIN + "/vrstartup",
        BIN + "/hellovr_sdl"};
    private static final String[] TREES = {"resources", "tools/vrlink"};
    private static final String[] LIB_DIRS = {BIN, "tools/vrlink/bin/linuxarm64"};
    private static final String VERSION = "bin/version.txt";

    private static final String[][] REFUSED_TREES = {{"drivers", "cv"}, {"drivers", "frame_hmd"},
        {"drivers", "deckard"}, {"drivers", "frame_controller"}, {"tools", "eyetracking"}};
    private static final List<String> REFUSED_NAMES = Arrays.asList("v4l2cam", "start_eyetracking.sh", "proxmicmute",
            "frame_controller", "firmware");
    private static final String[] REFUSED_PREFIXES = {"openocd", "program_ble"};
    private static final String[] REFUSED_SUFFIXES = {".hex", ".ihex"};

    // What Linux's image has of the libraries SteamVR needs (the start of their names).
    private static final String[] LINUX_LIBS = {"ld-linux-aarch64.so.1", "libc.so.6", "libm.so.6", "libdl.so.2",
        "libpthread.so.0", "librt.so.1", "libgcc_s.so.1", "libstdc++.so.6", "libSDL2-", "libpulse.so",
        "libpulse-simple", "libpipewire-", "libX11.so", "libX11-xcb", "libxcb", "libGL.so", "libEGL.so", "libGLEW",
        "libdrm.so", "libz.so", "libuuid.so", "libsystemd.so", "libcap.so", "libvulkan.so"};

    private static final int FILES_MAX = 20000;
    private static final int DEPTH_MAX = 32;
    private static final int AARCH64 = 183;

    private final Btrfs fs;
    private final Btrfs.Inode top;
    // Directories read so far, by path.
    private final Map<String, TreeMap<String, Btrfs.Inode>> dirs = new HashMap<String, TreeMap<String, Btrfs.Inode>>();

    // The files and symlinks to take, by path in the SteamVR folder.
    final TreeMap<String, Btrfs.Inode> wanted = new TreeMap<String, Btrfs.Inode>();
    // Libraries that neither SteamVR nor, as far as known, Linux has.
    final Set<String> unknownLibs = new TreeSet<String>();

    // SteamVR's folder in the filesystem (its trees are read, no file's data).
    SteamVrFiles(Btrfs fs) throws IOException {
        this.fs = fs;
        Btrfs.Inode d = fs.top();
        String at = "";
        for (String name : new String[] {"opt", "steamvr"}) {
            TreeMap<String, Btrfs.Inode> l = fs.list(d);
            d = l.get(name);
            if (d == null || !d.is(Btrfs.DIR)) {
                throw new ImportRefused("Expected SteamVR in /opt/steamvr; found no folder " + at + "/" + name + " ("
                        + (at.isEmpty() ? "/" : at) + " has " + names(l.keySet()) + ")");
            }
            at += "/" + name;
        }
        top = d;
    }

    private static String names(Iterable<String> l) {
        StringBuilder b = new StringBuilder();
        for (String s : l) {
            if (b.length() > 200) {
                return b.append(", ...").toString();
            }
            b.append(b.length() == 0 ? "" : ", ").append(ImportRefused.shown(s));
        }
        return b.length() == 0 ? "nothing" : b.toString();
    }

    // Why REL (a path in the SteamVR folder) is never taken, or null.
    static String refusal(String rel) {
        List<String> parts = new ArrayList<String>();
        for (String p : rel.toLowerCase(Locale.ROOT).replace('\\', '/').split("/")) {
            if (!p.isEmpty() && !p.equals(".")) {
                parts.add(p);
            }
        }
        for (String[] t : REFUSED_TREES) {
            for (int i = 0; i + t.length <= parts.size(); i++) {
                if (parts.subList(i, i + t.length).equals(Arrays.asList(t))) {
                    return "under " + t[0] + "/" + t[1];
                }
            }
        }
        if (parts.size() >= 3 && parts.get(0).equals("drivers") && parts.subList(2, parts.size()).contains("bin")) {
            return "a driver of the image";
        }
        for (String p : parts) {
            if (REFUSED_NAMES.contains(p)) {
                return "named " + p;
            }
            for (String x : REFUSED_PREFIXES) {
                if (p.startsWith(x)) {
                    return "a tool that programs a microcontroller";
                }
            }
            for (String x : REFUSED_SUFFIXES) {
                if (p.endsWith(x)) {
                    return "a firmware image";
                }
            }
        }
        return parts.contains("..") ? "outside the SteamVR folder" : null;
    }

    private static void check(String rel, String why) throws IOException {
        String r = refusal(rel);
        if (r != null) {
            throw new ImportRefused("The image has " + ImportRefused.shown(rel) + " (" + r + ") where only SteamVR's "
                    + "own files are expected (" + ImportRefused.shown(why) + ")");
        }
    }

    // REL without "." and "x/.."; it starts with ".." when it leaves the folder it is relative to.
    static String norm(String rel) {
        ArrayList<String> out = new ArrayList<String>();
        for (String p : rel.split("/")) {
            if (p.isEmpty() || p.equals(".")) {
                continue;
            }
            int n = out.size();
            if (p.equals("..") && n > 0 && !out.get(n - 1).equals("..")) {
                out.remove(n - 1);
            } else {
                out.add(p);
            }
        }
        StringBuilder b = new StringBuilder();
        for (String p : out) {
            b.append(b.length() == 0 ? "" : "/").append(p);
        }
        return b.toString();
    }

    private TreeMap<String, Btrfs.Inode> dir(String rel, Btrfs.Inode d) throws IOException {
        TreeMap<String, Btrfs.Inode> l = dirs.get(rel);
        if (l == null) {
            l = fs.list(d);
            dirs.put(rel, l);
        }
        return l;
    }

    // What is at REL, or null. A symlink on the way is not followed.
    private Btrfs.Inode find(String rel) throws IOException {
        Btrfs.Inode n = top;
        String at = "";
        for (String p : rel.split("/")) {
            if (!n.is(Btrfs.DIR)) {
                return null;
            }
            n = dir(at, n).get(p);
            if (n == null) {
                return null;
            }
            at = at.isEmpty() ? p : at + "/" + p;
        }
        return n;
    }

    // Every file and symlink at or under REL into TO, checked.
    private void walk(String rel, Btrfs.Inode n, String why, int depth, Map<String, Btrfs.Inode> to) throws IOException {
        check(rel, why);
        if (!n.is(Btrfs.DIR)) {
            if (!n.is(Btrfs.REGULAR) && !n.is(Btrfs.LINK)) {
                throw new ImportRefused("The image has " + ImportRefused.shown(rel) + ", which is not a plain file");
            }
            to.put(rel, n);
            if (to.size() > FILES_MAX) {
                throw new ImportRefused("The image's SteamVR has more than " + FILES_MAX + " files");
            }
            return;
        }
        if (depth > DEPTH_MAX) {
            throw new ImportRefused("The image's folders are nested too deeply at " + ImportRefused.shown(rel));
        }
        for (Map.Entry<String, Btrfs.Inode> e : dir(rel, n).entrySet()) {
            walk(rel + "/" + e.getKey(), e.getValue(), why, depth + 1, to);
        }
    }

    // Where the symlink at REL ends, in the SteamVR folder.
    private String resolve(String rel) throws IOException {
        String cur = rel;
        for (int i = 0; i < 40; i++) {
            Btrfs.Inode n = find(cur);
            if (n == null || !n.is(Btrfs.LINK)) {
                return cur;
            }
            String t = fs.link(n);
            String next;
            if (t.startsWith("/")) {
                next = norm(t);
            } else {
                next = norm("opt/steamvr/" + cur + "/../" + t);
            }
            if (!next.startsWith("opt/steamvr/")) {
                throw new ImportRefused("The image has a symlink " + ImportRefused.shown(rel)
                        + " that leaves the SteamVR folder (to " + ImportRefused.shown(t) + ")");
            }
            cur = next.substring("opt/steamvr/".length());
            check(cur, "the target of " + rel);
        }
        throw new ImportRefused("The image has a symlink loop at " + ImportRefused.shown(rel));
    }

    private void add(String rel, String why, ArrayDeque<String> queue) throws IOException {
        Btrfs.Inode n = find(rel);
        if (n == null) {
            int cut = rel.lastIndexOf('/');
            String parent = cut < 0 ? "" : rel.substring(0, cut);
            Btrfs.Inode d = cut < 0 ? top : find(parent);
            throw new ImportRefused("Expected /opt/steamvr/" + ImportRefused.shown(rel) + " (" + ImportRefused.shown(why)
                    + "); not found (/opt/steamvr/" + ImportRefused.shown(parent) + " has "
                    + (d == null || !d.is(Btrfs.DIR) ? "nothing: no such folder" : names(dir(parent, d).keySet())) + ")");
        }
        TreeMap<String, Btrfs.Inode> found = new TreeMap<String, Btrfs.Inode>();
        walk(rel, n, why, 0, found);
        for (Map.Entry<String, Btrfs.Inode> e : found.entrySet()) {
            if (wanted.containsKey(e.getKey())) {
                continue;
            }
            wanted.put(e.getKey(), e.getValue());
            if (wanted.size() > FILES_MAX) {
                throw new ImportRefused("The image's SteamVR has more than " + FILES_MAX + " files");
            }
            if (e.getValue().is(Btrfs.LINK)) {
                String to = resolve(e.getKey());
                if (!wanted.containsKey(to)) {
                    add(to, "the target of " + e.getKey(), queue);
                }
            } else {
                queue.add(e.getKey());
            }
        }
    }

    // --- the plan -----------------------------------------------------------------------------------------------------

    // Notes with the filesystem the data the plan reads and copies. Which libraries are needed is known only from the
    // files, so every library beside the programs is noted too: one reading of the image then does.
    void wantAll() throws IOException {
        ArrayDeque<String> q = new ArrayDeque<String>();
        base(q);
        for (Btrfs.Inode n : wanted.values()) {
            fs.want(n);
        }
        for (String d : LIB_DIRS) {
            Btrfs.Inode n = find(d);
            if (n == null || !n.is(Btrfs.DIR)) {
                continue;
            }
            for (Map.Entry<String, Btrfs.Inode> e : dir(d, n).entrySet()) {
                if (e.getValue().is(Btrfs.REGULAR) && e.getKey().contains(".so") && refusal(d + "/" + e.getKey()) == null) {
                    fs.want(e.getValue());
                }
            }
        }
        Btrfs.Inode v = find(VERSION);
        if (v != null && v.is(Btrfs.REGULAR) && v.size < 4096) {
            fs.want(v);
        }
    }

    private void base(ArrayDeque<String> queue) throws IOException {
        wanted.clear();
        unknownLibs.clear();
        for (String p : PROGRAMS) {
            add(p, "a program Steam Link needs", queue);
        }
        for (String t : TREES) {
            add(t, "files Steam Link needs", queue);
        }
    }

    // The whole set, from the data fetched so far. False: a library's data is still missing (noted for the next fetch).
    boolean plan() throws IOException {
        ArrayDeque<String> queue = new ArrayDeque<String>();
        base(queue);
        boolean all = true;
        while (!queue.isEmpty()) {
            String f = queue.remove();
            Btrfs.Inode n = wanted.get(f);
            if (!fs.here(n)) {
                fs.want(n);
                all = false;
                continue;
            }
            Elf e = Elf.read(fs, n, f);
            if (e == null) {
                continue;
            }
            for (String lib : e.needed) {
                String at = library(lib, f, e.paths);
                if (at == null) {
                    if (!linuxHas(lib)) {
                        unknownLibs.add(ImportRefused.shown(lib));
                    }
                } else if (!wanted.containsKey(at)) {
                    add(at, "needed by " + f, queue);
                }
            }
        }
        return all;
    }

    private static boolean linuxHas(String lib) {
        for (String p : LINUX_LIBS) {
            if (lib.startsWith(p)) {
                return true;
            }
        }
        return false;
    }

    // Where in the SteamVR folder the loader finds LIB for the program at REL, or null.
    private String library(String lib, String rel, List<String> paths) throws IOException {
        if (lib.isEmpty() || lib.indexOf('/') >= 0) {
            return null;
        }
        String origin = rel.substring(0, Math.max(rel.lastIndexOf('/'), 0));
        List<String> in = new ArrayList<String>();
        for (String p : paths) {
            if (p.contains("$ORIGIN") || p.contains("${ORIGIN}")) {
                in.add(norm(p.replace("${ORIGIN}", "$ORIGIN").replace("$ORIGIN", origin)));
            }
        }
        in.addAll(Arrays.asList(LIB_DIRS));
        for (String d : in) {
            if (d.equals("..") || d.startsWith("../")) {
                continue;
            }
            String at = norm(d + "/" + lib);
            if (find(at) != null) {
                return at;
            }
        }
        return null;
    }

    // The version the image names, or null.
    String version() throws IOException {
        Btrfs.Inode v = find(VERSION);
        if (v == null || !v.is(Btrfs.REGULAR) || v.size >= 4096 || !fs.here(v)) {
            return null;
        }
        byte[] b = new byte[64];
        return ImportRefused.shown(DiskImage.text(b, 0, fs.read(v, 0, b, 0, b.length)).trim());
    }

    // The bytes of all wanted files together.
    long bytes() throws IOException {
        long n = 0;
        for (Btrfs.Inode i : wanted.values()) {
            if (i.size > Squashfs.MAX || (n += i.size) > 2 * Squashfs.MAX) {
                throw new ImportRefused("The image's SteamVR is larger than " + SettingsStore.size(2 * Squashfs.MAX));
            }
        }
        return n;
    }

    // --- ELF ----------------------------------------------------------------------------------------------------------

    // The dynamic section of a 64-bit little-endian ELF file: the libraries it needs and where it looks for them.
    private static final class Elf {
        private static final int TABLE_MAX = 1 << 20;
        final List<String> needed = new ArrayList<String>();
        final List<String> paths = new ArrayList<String>();

        // Null: not an ELF file.
        static Elf read(Btrfs fs, Btrfs.Inode f, String rel) throws IOException {
            byte[] h = part(fs, f, 0, 64);
            if (h == null || Le.i32(h, 0) != 0x464c457f) {
                return null;
            }
            if (h[4] != 2 || h[5] != 1 || Le.u16(h, 18) != AARCH64) {
                throw new ImportRefused("Expected arm64 programs; found " + ImportRefused.shown(rel) + " for machine "
                        + Le.u16(h, 18));
            }
            Elf e = new Elf();
            int size = Le.u16(h, 54);
            int count = Le.u16(h, 56);
            byte[] ph = part(fs, f, Le.i64(h, 32), (long) size * count);
            if (ph == null || size < 56) {
                throw damaged(rel);
            }
            int dyn = -1;
            for (int i = 0; i < count; i++) {
                if (Le.i32(ph, i * size) == 2) {
                    dyn = i * size;
                }
            }
            if (dyn < 0) {
                return e;
            }
            byte[] d = part(fs, f, Le.i64(ph, dyn + 8), Le.i64(ph, dyn + 32));
            if (d == null) {
                throw damaged(rel);
            }
            long table = -1;
            long length = -1;
            int n = 0;
            for (; n + 16 <= d.length && Le.i64(d, n) != 0; n += 16) {
                long tag = Le.i64(d, n);
                table = tag == 5 ? Le.i64(d, n + 8) : table;
                length = tag == 10 ? Le.i64(d, n + 8) : length;
            }
            if (table < 0 || length < 0) {
                return e;
            }
            byte[] s = null;
            for (int i = 0; i < count && s == null; i++) {
                long va = Le.i64(ph, i * size + 16);
                if (Le.i32(ph, i * size) == 1 && table >= va && table - va < Le.i64(ph, i * size + 32)) {
                    s = part(fs, f, Le.i64(ph, i * size + 8) + table - va, length);
                }
            }
            if (s == null) {
                throw damaged(rel);
            }
            List<String> rpath = new ArrayList<String>();
            for (int i = 0; i < n; i += 16) {
                long tag = Le.i64(d, i);
                long at = Le.i64(d, i + 8);
                if (tag != 1 && tag != 15 && tag != 29) {
                    continue;
                }
                if (at < 0 || at >= s.length) {
                    throw damaged(rel);
                }
                String v = DiskImage.text(s, (int) at, s.length - (int) at);
                if (tag == 1) {
                    e.needed.add(v);
                } else {
                    (tag == 29 ? e.paths : rpath).addAll(Arrays.asList(v.split(":")));
                }
            }
            if (e.paths.isEmpty()) {
                e.paths.addAll(rpath);
            }
            return e;
        }

        private static IOException damaged(String rel) {
            return new IOException("the image's " + ImportRefused.shown(rel) + " is damaged");
        }

        // LEN bytes of F at OFF; null when they are not in the file or too many.
        private static byte[] part(Btrfs fs, Btrfs.Inode f, long off, long len) throws IOException {
            if (off < 0 || len < 0 || len > TABLE_MAX || off > f.size - len) {
                return null;
            }
            byte[] b = new byte[(int) len];
            fs.read(f, off, b, 0, b.length);
            return b;
        }
    }
}
