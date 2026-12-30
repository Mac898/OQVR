// SPDX-License-Identifier: GPL-3.0-or-later
// SHA-256 in pieces (FIPS 180-4). The browser's own takes the whole of the data at once, and a backup has 7 GB.
// As a worker this file takes one File and answers {hash} or {error}.

const K = Int32Array.of(
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
	0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
	0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
	0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
	0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
	0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2);

export class Sha256 {
	#h = Int32Array.of(0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19);
	#w = new Int32Array(64);
	#rest = new Uint8Array(64);
	#length = 0;

	// Written for speed: p[q] << 24 in place of a DataView, and "| 0" after each addition, make it more than twice as fast
	#blocks(p, from, to) {
		const w = this.#w, h = this.#h;
		for (; from < to; from += 64) {
			for (let t = 0, q = from; t < 16; t++, q += 4)
				w[t] = p[q] << 24 | p[q + 1] << 16 | p[q + 2] << 8 | p[q + 3];
			for (let t = 16; t < 64; t++) {
				const x = w[t - 15] | 0, y = w[t - 2] | 0;
				w[t] = (((w[t - 16] | 0) + (w[t - 7] | 0) | 0) + ((x >>> 7 | x << 25) ^ (x >>> 18 | x << 14) ^ x >>> 3) | 0)
					+ ((y >>> 17 | y << 15) ^ (y >>> 19 | y << 13) ^ y >>> 10) | 0;
			}
			let a = h[0] | 0, b = h[1] | 0, c = h[2] | 0, d = h[3] | 0, e = h[4] | 0, f = h[5] | 0, g = h[6] | 0, i = h[7] | 0;
			for (let t = 0; t < 64; t++) {
				const one = (((i + ((e >>> 6 | e << 26) ^ (e >>> 11 | e << 21) ^ (e >>> 25 | e << 7)) | 0) + (g ^ e & (f ^ g)) | 0) + (K[t] | 0) | 0) + (w[t] | 0) | 0;
				const two = ((a >>> 2 | a << 30) ^ (a >>> 13 | a << 19) ^ (a >>> 22 | a << 10)) + (a & b | c & (a | b)) | 0;
				i = g; g = f; f = e; e = d + one | 0;
				d = c; c = b; b = a; a = one + two | 0;
			}
			h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += i;
		}
	}

	add(bytes) {
		const have = this.#length % 64;
		let at = 0;
		this.#length += bytes.length;
		if (have) {
			at = Math.min(64 - have, bytes.length);
			this.#rest.set(bytes.subarray(0, at), have);
			if (have + at < 64)
				return this;
			this.#blocks(this.#rest, 0, 64);
		}
		const end = at + (bytes.length - at & ~63);
		this.#blocks(bytes, at, end);
		this.#rest.set(bytes.subarray(end));
		return this;
	}

	// The hash in hex. Nothing can be added afterwards.
	hex() {
		const n = this.#length, tail = new Uint8Array(1 + (119 - n % 64) % 64 + 8);
		tail[0] = 0x80;
		new DataView(tail.buffer).setBigUint64(tail.length - 8, BigInt(n) * 8n);
		this.add(tail);
		return Array.from(this.#h, x => (x >>> 0).toString(16).padStart(8, "0")).join("");
	}
}

if (globalThis.WorkerGlobalScope)
	onmessage = async ({ data }) => {
		try {
			const h = new Sha256();
			for (let at = 0; at < data.size; at += 4 << 20)
				h.add(new Uint8Array(await data.slice(at, at + (4 << 20)).arrayBuffer()));
			postMessage({ hash: h.hex() });
		} catch (e) {
			postMessage({ error: e.message });
		}
	};
