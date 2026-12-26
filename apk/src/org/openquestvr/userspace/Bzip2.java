// SPDX-License-Identifier: GPL-3.0-or-later
//
// A bzip2 file as a stream. The format's blocks are independent and start with a 48-bit mark, so the reader cuts the
// file at the marks and several threads decode the blocks. At most a few blocks are in memory. A block must end where
// the next mark is and have its checksum. The input is not trusted. Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.io.EOFException;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayDeque;
import java.util.Arrays;
import java.util.concurrent.Callable;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;

final class Bzip2 extends InputStream {
    private static final long BLOCK = 0x314159265359L;
    private static final long END = 0x177245385090L;
    private static final long MARK = (1L << 48) - 1;
    private static final int BLOCK_MAX = 900000;
    // A block's compressed size is at most a little over its content's.
    private static final int PACKED_MAX = 2 << 20;
    // For each byte value, the shifts at which bits 24 to 31 of the register may belong to a mark.
    private static final byte[] SHIFTS = new byte[256];
    private static final int[] CRC = new int[256];

    static {
        for (int i = 0; i < 256; i++) {
            int c = i << 24;
            for (int k = 0; k < 8; k++) {
                c = c < 0 ? c << 1 ^ 0x04c11db7 : c << 1;
            }
            CRC[i] = c;
        }
        for (int s = 0; s < 8; s++) {
            SHIFTS[(int) (BLOCK >>> (24 - s)) & 0xff] |= 1 << s;
            SHIFTS[(int) (END >>> (24 - s)) & 0xff] |= 1 << s;
        }
    }

    private static IOException bad(String what) {
        return new IOException("the bzip2 data is damaged (" + what + ")");
    }

    private final InputStream in;
    private final ExecutorService pool;
    private final int ahead;
    private final ArrayDeque<Future<byte[]>> blocks = new ArrayDeque<Future<byte[]>>();

    // The cutter: compressed bytes from the current block's mark on, and the last 64 bits read.
    private final byte[] buf = new byte[1 << 16];
    private int bufAt;
    private int bufLen;
    private byte[] packed = new byte[1 << 20];
    private int packedLen;
    private long reg;
    private long bitsRead;
    // The mark before the bytes in PACKED: inside a block; the bit in packed[0] where its content starts.
    private boolean inBlock;
    private int firstBit;
    private boolean atEnd;
    private boolean sawEnd;

    // The block being handed out: its bytes with the first run-length coding still in them.
    private byte[] cur = new byte[0];
    private int curAt;
    private int same;           // equal bytes in a row so far (4: a count follows)
    private int last = -1;
    private int repeat;

    Bzip2(InputStream in, int threads) throws IOException {
        this.in = in;
        ahead = threads + 2;
        int[] head = {'B', 'Z', 'h'};
        for (int h : head) {
            if (in.read() != h) {
                throw bad("no bzip2 header");
            }
        }
        int level = in.read();
        if (level < '1' || level > '9') {
            throw bad("header");
        }
        pool = Executors.newFixedThreadPool(threads);
    }

    // The next block to the decoders; false when the file is at its end.
    private boolean cut() throws IOException {
        while (!atEnd) {
            if (bufAt == bufLen) {
                bufLen = in.read(buf);
                bufAt = 0;
                if (bufLen <= 0) {
                    atEnd = true;
                    if (!sawEnd) {
                        throw new EOFException();
                    }
                    return false;
                }
            }
            byte b = buf[bufAt++];
            reg = reg << 8 | b & 0xff;
            bitsRead += 8;
            if (inBlock) {
                if (packedLen == packed.length) {
                    if (packedLen >= PACKED_MAX) {
                        throw bad("no end of a block");
                    }
                    packed = Arrays.copyOf(packed, packedLen * 2);
                }
                packed[packedLen++] = b;
            }
            int shifts = SHIFTS[(int) (reg >>> 24) & 0xff];
            for (int s = 0; shifts != 0; s++, shifts = (shifts & 0xff) >>> 1) {
                long m = reg >>> s & MARK;
                if ((shifts & 1) == 0 || m != BLOCK && m != END || bitsRead < 48 + s) {
                    continue;
                }
                boolean had = inBlock;
                if (had) {
                    final byte[] data = Arrays.copyOf(packed, packedLen);
                    final int from = firstBit;
                    final int to = packedLen * 8 - s - 48;
                    blocks.add(pool.submit(new Callable<byte[]>() {
                        @Override
                        public byte[] call() throws IOException {
                            return new Block(data, from, to).decode();
                        }
                    }));
                }
                inBlock = m == BLOCK;
                sawEnd = !inBlock;
                // The bits of this byte after the mark belong to the block.
                packedLen = 0;
                firstBit = 0;
                if (inBlock && s > 0) {
                    packed[packedLen++] = b;
                    firstBit = 8 - s;
                }
                if (had) {
                    return true;
                }
                break;
            }
        }
        return false;
    }

    private boolean nextBlock() throws IOException {
        while (blocks.size() < ahead && cut()) {
            // the decoders work ahead
        }
        Future<byte[]> f = blocks.poll();
        if (f == null) {
            return false;
        }
        try {
            cur = f.get();
        } catch (InterruptedException e) {
            throw new IOException("interrupted");
        } catch (ExecutionException e) {
            if (e.getCause() instanceof IOException) {
                throw (IOException) e.getCause();
            }
            throw bad(String.valueOf(e.getCause()));
        }
        curAt = 0;
        same = 0;
        last = -1;
        return true;
    }

    @Override
    public int read() throws IOException {
        byte[] b = new byte[1];
        return read(b, 0, 1) < 0 ? -1 : b[0] & 0xff;
    }

    @Override
    public int read(byte[] b, int off, int len) throws IOException {
        if (len == 0) {
            return 0;
        }
        int o = off;
        int stop = off + len;
        while (o < stop) {
            if (repeat > 0) {
                int n = Math.min(repeat, stop - o);
                Arrays.fill(b, o, o + n, (byte) last);
                o += n;
                repeat -= n;
            } else if (curAt == cur.length) {
                if (o > off) {
                    break;
                }
                if (!nextBlock()) {
                    return -1;
                }
            } else if (same == 4) {
                repeat = cur[curAt++] & 0xff;
                same = 0;
            } else {
                int c = cur[curAt++] & 0xff;
                same = c == last ? same + 1 : 1;
                last = c;
                b[o++] = (byte) c;
            }
        }
        return o - off;
    }

    @Override
    public void close() throws IOException {
        pool.shutdownNow();
        in.close();
    }

    // One block's bits [from, to) and its decoder.
    private static final class Block {
        private final byte[] d;
        private int bit;
        private final int to;

        Block(byte[] d, int from, int to) {
            this.d = d;
            bit = from;
            this.to = to;
        }

        // N bits (at most 24), most significant first.
        private int bits(int n) throws IOException {
            int v = peek(n);
            bit += n;
            if (bit > to) {
                throw bad("a block ends early");
            }
            return v;
        }

        private int peek(int n) {
            int i = bit >> 3;
            int w = 0;
            for (int k = 0; k < 4; k++) {
                w = w << 8 | (i + k < d.length ? d[i + k] & 0xff : 0);
            }
            return w << (bit & 7) >>> 32 - n;
        }

        byte[] decode() throws IOException {
            int sum = bits(16) << 16;
            sum |= bits(16);
            if (bits(1) != 0) {
                throw bad("randomised block");
            }
            int first = bits(24);
            int[] used = new int[256];
            int symbols = 0;
            int map = bits(16);
            for (int i = 0; i < 16; i++) {
                if ((map & 0x8000 >> i) != 0) {
                    int m = bits(16);
                    for (int j = 0; j < 16; j++) {
                        if ((m & 0x8000 >> j) != 0) {
                            used[symbols++] = i * 16 + j;
                        }
                    }
                }
            }
            int tables = bits(3);
            int count = bits(15);
            if (symbols == 0 || tables < 2 || tables > 6 || count == 0) {
                throw bad("block header");
            }
            byte[] select = new byte[count];
            int[] order = {0, 1, 2, 3, 4, 5};
            for (int i = 0; i < count; i++) {
                int j = 0;
                while (bits(1) != 0) {
                    if (++j >= tables) {
                        throw bad("table order");
                    }
                }
                int t = order[j];
                System.arraycopy(order, 0, order, 1, j);
                order[0] = t;
                select[i] = (byte) t;
            }
            int alphabet = symbols + 2;
            Codes[] codes = new Codes[tables];
            for (int t = 0; t < tables; t++) {
                byte[] len = new byte[alphabet];
                int l = bits(5);
                for (int i = 0; i < alphabet; i++) {
                    while (true) {
                        if (l < 1 || l > 20) {
                            throw bad("code length");
                        }
                        if (bits(1) == 0) {
                            break;
                        }
                        l += bits(1) == 0 ? 1 : -1;
                    }
                    len[i] = (byte) l;
                }
                codes[t] = new Codes(len);
            }
            int[] tt = new int[BLOCK_MAX];
            int[] counts = new int[257];
            int n = 0;
            int run = 0;
            int step = 1;
            int eob = alphabet - 1;
            int group = 0;
            int left = 0;
            Codes c = null;
            while (true) {
                if (left == 0) {
                    if (group == count) {
                        throw bad("tables");
                    }
                    c = codes[select[group++]];
                    left = 50;
                }
                left--;
                int s = symbol(c);
                if (s < 2) {
                    run += step << s;
                    step <<= 1;
                    if (run > BLOCK_MAX - n) {
                        throw bad("block size");
                    }
                    continue;
                }
                if (run > 0) {
                    int b = used[0];
                    counts[b + 1] += run;
                    Arrays.fill(tt, n, n + run, b);
                    n += run;
                    run = 0;
                }
                step = 1;
                if (s == eob) {
                    break;
                }
                if (n == BLOCK_MAX) {
                    throw bad("block size");
                }
                int b = used[s - 1];
                System.arraycopy(used, 0, used, 1, s - 1);
                used[0] = b;
                counts[b + 1]++;
                tt[n++] = b;
            }
            if (bit != to || first >= n) {
                throw bad("a block does not end at the next one");
            }
            // The inverse Burrows-Wheeler transform.
            for (int i = 0; i < 256; i++) {
                counts[i + 1] += counts[i];
            }
            for (int i = 0; i < n; i++) {
                tt[counts[tt[i] & 0xff]++] |= i << 8;
            }
            byte[] out = new byte[n];
            int p = tt[first] >>> 8;
            int crc = -1;
            int last = -1;
            int same = 0;
            for (int i = 0; i < n; i++) {
                int e = tt[p];
                int b = e & 0xff;
                out[i] = (byte) b;
                p = e >>> 8;
                // The checksum is of the content, with the runs written out: four equal bytes, then how many more.
                if (same == 4) {
                    for (int k = 0; k < b; k++) {
                        crc = crc << 8 ^ CRC[crc >>> 24 ^ last];
                    }
                    same = 0;
                    last = -1;
                    continue;
                }
                same = b == last ? same + 1 : 1;
                last = b;
                crc = crc << 8 ^ CRC[crc >>> 24 ^ b];
            }
            if (~crc != sum) {
                throw bad("a block's checksum");
            }
            return out;
        }

        private int symbol(Codes c) throws IOException {
            int v = peek(20);
            int l = c.quick[v >>> 10];
            if (l != 0) {
                bit += l & 31;
                l >>= 5;
            } else {
                int n = 11;
                while (n <= 20 && v >>> 20 - n > c.limit[n]) {
                    n++;
                }
                if (n > 20) {
                    throw bad("code");
                }
                int i = (v >>> 20 - n) - c.base[n];
                if (i < 0 || i >= c.perm.length) {
                    throw bad("code");
                }
                bit += n;
                l = c.perm[i];
            }
            if (bit > to) {
                throw bad("a block ends early");
            }
            return l;
        }
    }

    // One Huffman code: symbols by code order, and for codes of up to 10 bits a table (symbol << 5 | length).
    private static final class Codes {
        final int[] perm;
        final int[] limit = new int[21];
        final int[] base = new int[21];
        final int[] quick = new int[1024];

        Codes(byte[] len) throws IOException {
            perm = new int[len.length];
            int code = 0;
            int i = 0;
            for (int l = 1; l <= 20; l++) {
                base[l] = code - i;
                for (int s = 0; s < len.length; s++) {
                    if (len[s] == l) {
                        if (code >= 1 << l) {
                            throw bad("code lengths");
                        }
                        if (l <= 10) {
                            Arrays.fill(quick, code << 10 - l, code + 1 << 10 - l, s << 5 | l);
                        }
                        perm[i++] = s;
                        code++;
                    }
                }
                limit[l] = code - 1;
                code <<= 1;
            }
        }
    }
}
