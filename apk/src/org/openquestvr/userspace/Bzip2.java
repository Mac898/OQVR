// SPDX-License-Identifier: GPL-3.0-or-later
//
// A bzip2 file as a stream. The format's blocks are independent and start with a 48-bit mark, so the reader cuts the
// file at the marks and several threads decode the blocks. At most a few blocks are in memory. A block must end where
// the next mark is and have its checksum. The input is not trusted.
//
// The first reading notes where each block is and what it holds (Index). A second one can then be opened for a few
// ranges: it decodes only the blocks that have them, and skip() passes the rest. Plain Java: tested on the JDK.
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
    private static final int HEADER = 4;
    private static final int SKIP_MAX = 1 << 26;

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

    // The blocks read so far, in order: the bits of the file with a block's content, and where its bytes start in the
    // unpacked data.
    static final class Index {
        // Ten times what a 4 GB file has at the usual block size; 3 MiB. A file with more is read from its start again.
        private static final int BLOCKS_MAX = 1 << 17;
        private long[] from = new long[1024];
        private long[] to = new long[1024];
        private long[] at = new long[1024];
        private int count;
        private long size;
        private boolean tooMany;

        private void add(Cut c, long length) {
            if (tooMany || count == BLOCKS_MAX) {
                tooMany = true;
                return;
            }
            if (count == from.length) {
                from = Arrays.copyOf(from, count * 2);
                to = Arrays.copyOf(to, count * 2);
                at = Arrays.copyOf(at, count * 2);
            }
            from[count] = c.from;
            to[count] = c.to;
            at[count++] = size;
            size += length;
        }

        private long end(int i) {
            return i + 1 < count ? at[i + 1] : size;
        }

        // Whether it has all of the first BYTES unpacked bytes.
        boolean covers(long bytes) {
            return !tooMany && size >= bytes;
        }
    }

    // A block on its way through the decoders: its bits in the file and, in a second reading, its place in the index.
    private static final class Cut {
        final long from;
        final long to;
        final int number;
        final Future<Block> block;

        Cut(long from, long to, int number, Future<Block> block) {
            this.from = from;
            this.to = to;
            this.number = number;
            this.block = block;
        }
    }

    private final InputStream in;
    private final ExecutorService pool;
    private final int ahead;
    private final ArrayDeque<Cut> blocks = new ArrayDeque<Cut>();
    final Index index;

    // A second reading: the ranges wanted (null in a first one), the next block and range to look at, the bytes of the
    // file passed, and the place in the unpacked data.
    private final long[][] ranges;
    private int nextBlock;
    private int nextRange;
    private long filePos;
    private long pos;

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
        index = new Index();
        ranges = null;
        pool = Executors.newFixedThreadPool(threads);
    }

    // The same file from its start again, for RANGES of the unpacked data ({from, to}, rising, apart). Only they can
    // be read; the caller skips what is between them.
    Bzip2(InputStream in, int threads, Index index, long[][] ranges) {
        this.in = in;
        ahead = threads + 2;
        this.index = index;
        this.ranges = ranges;
        pool = Executors.newFixedThreadPool(threads);
    }

    private void decode(final byte[] data, final int first, final int end, long from, int number) {
        blocks.add(new Cut(from, from + end - first, number, pool.submit(new Callable<Block>() {
            @Override
            public Block call() throws IOException {
                Block b = new Block(data, first, end);
                b.decode();
                return b;
            }
        })));
    }

    // The next block with wanted data to the decoders; false when there is none.
    private boolean pick() throws IOException {
        for (; nextBlock < index.count; nextBlock++) {
            while (nextRange < ranges.length && ranges[nextRange][1] <= index.at[nextBlock]) {
                nextRange++;
            }
            if (nextRange == ranges.length) {
                return false;
            }
            if (ranges[nextRange][0] < index.end(nextBlock)) {
                long from = index.from[nextBlock];
                long to = index.to[nextBlock];
                pass((from >> 3) - filePos);
                byte[] data = new byte[(int) ((to + 7 >> 3) - (from >> 3))];
                DiskImage.full(in, data, 0, data.length);
                filePos += data.length;
                int first = (int) (from & 7);
                decode(data, first, first + (int) (to - from), from, nextBlock++);
                return true;
            }
        }
        return false;
    }

    // N bytes of the file passed: by a seek where the stream has one, else read.
    private void pass(long n) throws IOException {
        while (n > 0) {
            long k;
            try {
                k = in.skip(Math.min(n, SKIP_MAX));
            } catch (IOException e) {
                k = 0;          // not a file that can seek; a real fault comes back with the read
            }
            if (k <= 0) {
                k = in.read(buf, 0, (int) Math.min(n, buf.length));
                if (k < 0) {
                    throw new EOFException();
                }
            }
            n -= k;
            filePos += k;
        }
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
                    decode(Arrays.copyOf(packed, packedLen), firstBit, packedLen * 8 - s - 48,
                            HEADER * 8 + bitsRead - packedLen * 8L + firstBit, -1);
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
        workAhead();
        Cut c = blocks.poll();
        if (c == null) {
            return false;
        }
        Block b;
        try {
            b = c.block.get();
        } catch (InterruptedException e) {
            throw new IOException("interrupted");
        } catch (ExecutionException e) {
            if (e.getCause() instanceof IOException) {
                throw (IOException) e.getCause();
            }
            throw bad(String.valueOf(e.getCause()));
        }
        if (ranges == null) {
            index.add(c, b.length);
        } else if (index.at[c.number] != pos) {
            throw new IllegalStateException("data that was not asked for");
        } else if (index.end(c.number) - pos != b.length) {
            throw bad("the file has changed");
        }
        cur = b.out;
        curAt = 0;
        same = 0;
        last = -1;
        return true;
    }

    private void workAhead() throws IOException {
        while (blocks.size() < ahead && (ranges == null ? cut() : pick())) {
            // the decoders work ahead
        }
    }

    // In a second reading, blocks nobody wants are passed without being decoded.
    @Override
    public long skip(long n) throws IOException {
        if (ranges == null) {
            return super.skip(n);
        }
        long to = pos + Math.max(n, 0);
        byte[] b = new byte[1 << 16];
        while (pos < to) {
            if (repeat == 0 && curAt == cur.length) {
                workAhead();
                long next = blocks.isEmpty() ? to : index.at[blocks.peek().number];
                if (next > pos) {
                    pos = Math.min(next, to);
                    continue;
                }
            }
            if (read(b, 0, (int) Math.min(to - pos, b.length)) < 0) {
                throw new EOFException();
            }
        }
        return Math.max(n, 0);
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
        pos += o - off;
        return o - off;
    }

    @Override
    public void close() throws IOException {
        pool.shutdownNow();
        in.close();
    }

    // One block's bits [from, to) and its decoder. OUT: its bytes, the first run-length coding still in them; LENGTH:
    // how many they are without it.
    private static final class Block {
        private byte[] d;
        private int bit;
        private final int to;
        byte[] out;
        long length;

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

        void decode() throws IOException {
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
            out = new byte[n];
            length = n;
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
                    length += b - 1;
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
            d = null;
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
