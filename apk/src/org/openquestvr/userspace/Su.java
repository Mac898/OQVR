// SPDX-License-Identifier: GPL-3.0-or-later
//
// The one place the app runs something as root: `su -c COMMAND`, its output (both streams) handed on line by line.
// Every run has a limit on silence: when no line comes for that long, the caller gets a TimeoutException instead of
// waiting for ever (a root tool whose prompt nobody answers, an Android service that hangs). The su client is then
// ended and its output closed, so that a script still at work under the root tool's daemon finds nobody reading and
// stops by itself (launch.sh undoes what it changed).
//
// The output is read by a thread of its own, because a blocked read cannot be ended from outside on every Java: a run
// that is given up leaves that thread behind until the process's last output handle is closed. Plain Java: tested on
// the JDK with a stand-in su.
package org.openquestvr.userspace;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.Closeable;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.Charset;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

final class Su {
    interface Lines {
        void line(String line) throws IOException;
    }

    // There is no su to run: this boot has no root yet.
    static final class NoSuException extends IOException {
        private static final long serialVersionUID = 1;

        NoSuException() {
            super("no su on this headset: a working su (root) is required");
        }
    }

    static final class TimeoutException extends IOException {
        private static final long serialVersionUID = 1;

        TimeoutException(long ms) {
            super("no answer from the root step for " + ms / 1000 + " s: stopped waiting for it");
        }
    }

    // The scripts print as they go. Their longest silent stretches with a limit of their own: 150 s for a clean-up that
    // waits for a step still at work, 60 s for the services' restart. What has none (hashing a large APK, `sync`, the
    // volume tool's check in a launch, the root tool's prompt) has this one.
    static final long SCRIPT_MS = 180000;
    // The volume tool is silent while it reads every canary, or syncs what a create has written.
    static final long TOOL_MS = 1800000;
    // `su -c id`: only the prompt.
    static final long PROMPT_MS = 90000;

    // The longest line handed on; the rest of a longer one is dropped.
    private static final int LINE_MAX = 1 << 20;
    // Lines read ahead of the caller; the process waits when it is that far ahead.
    private static final int AHEAD = 256;
    private static final Charset UTF8 = Charset.forName("UTF-8");
    // The program; a test puts its own here.
    static String program = "su";

    private Su() {
    }

    // `sh SCRIPT ARGS` as root: its output, at most about MAX characters (the rest is read and dropped).
    static String capture(File script, String args, int max) throws IOException, InterruptedException {
        return capture("sh " + script.getAbsolutePath() + " " + args, null, max, SCRIPT_MS);
    }

    static String capture(String command, byte[] input, final int max, long silenceMs)
            throws IOException, InterruptedException {
        final StringBuilder b = new StringBuilder();
        run(command, input, silenceMs, new Lines() {
            @Override
            public void line(String line) {
                if (b.length() < max) {
                    b.append(line).append('\n');
                }
            }
        });
        return b.toString();
    }

    // COMMAND as root with INPUT on its standard input (null: none); each line of its output goes to OUT on the
    // calling thread. Returns the exit status.
    static int run(String command, byte[] input, long silenceMs, Lines out) throws IOException, InterruptedException {
        ProcessBuilder pb = new ProcessBuilder(program, "-c", command);
        pb.redirectErrorStream(true);
        Process p;
        try {
            p = pb.start();
        } catch (IOException e) {
            throw new NoSuException();
        }
        feed(p.getOutputStream(), input);
        Reader r = new Reader(p);
        r.start();
        boolean done = false;
        try {
            while (true) {
                Object o = r.queue.poll(silenceMs, TimeUnit.MILLISECONDS);
                if (o == null) {
                    throw new TimeoutException(silenceMs);
                }
                if (o instanceof Integer) {
                    done = true;
                    return (Integer) o;
                }
                out.line((String) o);
            }
        } finally {
            if (!done) {
                r.giveUp();
            }
        }
    }

    // The input goes from a thread of its own: a process that never reads it would block the caller past every limit.
    private static void feed(final OutputStream to, final byte[] input) {
        if (input == null) {
            close(to);
            return;
        }
        background("su-input", new Runnable() {
            @Override
            public void run() {
                try {
                    to.write(input);
                } catch (IOException e) {
                    // the process ended before it read everything; its output says why
                } finally {
                    close(to);
                }
            }
        });
    }

    private static void background(String name, Runnable r) {
        Thread t = new Thread(r, name);
        t.setDaemon(true);
        t.start();
    }

    private static void close(Closeable c) {
        try {
            c.close();
        } catch (IOException e) {
            // nothing left to lose: the process is gone or was given up
        }
    }

    // Lines, then the exit status, into the queue.
    private static final class Reader extends Thread {
        final BlockingQueue<Object> queue = new LinkedBlockingQueue<Object>(AHEAD);
        private final Process process;
        private volatile boolean givenUp;

        Reader(Process p) {
            super("su-output");
            process = p;
            setDaemon(true);
        }

        void giveUp() {
            givenUp = true;
            process.destroy();
            interrupt();
            // On Android the close ends a blocked read at once; elsewhere it may block itself, so not on this thread.
            background("su-close", new Runnable() {
                @Override
                public void run() {
                    close(process.getInputStream());
                }
            });
        }

        @Override
        public void run() {
            try {
                InputStream in = new BufferedInputStream(process.getInputStream(), 1 << 16);
                try {
                    lines(in);
                } catch (IOException e) {
                    // the output ended early: the caller sees that the closing line is missing
                } finally {
                    close(in);
                }
                queue.put(Integer.valueOf(process.waitFor()));
            } catch (InterruptedException e) {
                // given up: nobody reads the queue any more
            }
        }

        // Split at newlines only (not at carriage returns, as BufferedReader does): a log's own bytes must not break
        // the scripts' line prefixes.
        private void lines(InputStream in) throws IOException, InterruptedException {
            ByteArrayOutputStream line = new ByteArrayOutputStream();
            int c;
            while (!givenUp && (c = in.read()) >= 0) {
                if (c == '\n') {
                    queue.put(new String(line.toByteArray(), UTF8));
                    line.reset();
                } else if (line.size() < LINE_MAX) {
                    line.write(c);
                }
            }
            if (line.size() > 0) {
                queue.put(new String(line.toByteArray(), UTF8));
            }
        }
    }
}
