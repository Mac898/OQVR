// SPDX-License-Identifier: GPL-3.0-or-later
// The page's end of the headset's own USB interface: userspace/oqvr-usb/README.md describes the protocol.

export const INTERFACE = { classCode: 0xff, subclassCode: 0x4f, protocolCode: 0x51 };
const MAGIC = 0x3155514f;	// "OQU1", little-endian
const REQUEST = 1, OK = 2, ERR = 3, INFO = 4, DATA = 5;
const FRAME = 16, TEXT_MAX = 64 << 10, DATA_MAX = 128 << 10;
const RESET = { requestType: "vendor", recipient: "interface", request: 1, value: 0 };

export class LinkError extends Error {}

// The headset said no. code is its first word.
export class Refused extends LinkError {
	constructor(text) {
		const at = text.indexOf(" ");
		super(text.slice(at + 1));
		this.code = text.slice(0, at);
	}
}

const ascii = bytes => new TextDecoder().decode(bytes);

function findInterface(device) {
	for (const c of device.configurations)
		for (const { interfaceNumber, alternates: [a] } of c.interfaces)
			if (a.interfaceClass === INTERFACE.classCode && a.interfaceSubclass === INTERFACE.subclassCode
				&& a.interfaceProtocol === INTERFACE.protocolCode) {
				const end = direction => a.endpoints.find(e => e.type === "bulk" && e.direction === direction).endpointNumber;
				return { configuration: c.configurationValue, number: interfaceNumber, in: end("in"), out: end("out") };
			}
	throw new LinkError("This headset is not running the installer.");
}

export class Link {
	#device;
	#at;
	#token;
	#silence;
	#busy = false;
	facts = {};	// what the headset says of itself: role, writes, model, version

	constructor(device, silence = 15000) {	// the headset says something every 2 s while it works or waits for the user
		this.#device = device;
		this.#at = findInterface(device);
		this.#silence = silence;
	}

	async open() {
		await this.#device.open();
		if (this.#device.configuration?.configurationValue !== this.#at.configuration)
			await this.#device.selectConfiguration(this.#at.configuration);
		await this.#device.claimInterface(this.#at.number);
		await this.#hello();
	}

	async close() {
		if (this.#device.opened)
			await this.#device.close();
	}

	async #limited(transfer) {
		let timer;
		const late = new Promise((_, reject) => {
			timer = setTimeout(() => reject(new LinkError("The headset does not answer. Unplug it and try again.")), this.#silence);
		});
		try {
			return await Promise.race([transfer, late]);
		} catch (e) {
			throw e instanceof LinkError ? e : new LinkError("The connection to the headset was lost.");
		} finally {
			clearTimeout(timer);
		}
	}

	// The headset stops what it does and forgets this session. A write under way goes on: then it says it is busy.
	async #reset() {
		const r = await this.#limited(this.#device.controlTransferOut({ ...RESET, index: this.#at.number }));
		if (r.status !== "ok")
			throw new LinkError("The headset is still busy. Wait a minute and try again.");
	}

	async #in(length) {
		const r = await this.#limited(this.#device.transferIn(this.#at.in, length));
		if (r.status !== "ok")
			throw new LinkError("The connection to the headset was lost.");
		return new Uint8Array(r.data.buffer, r.data.byteOffset, r.data.byteLength);
	}

	async #send(type, bytes) {
		const head = new DataView(new ArrayBuffer(FRAME));
		[MAGIC, type, bytes.length, 0].forEach((v, i) => head.setUint32(4 * i, v, true));
		for (const part of [head.buffer, bytes]) {
			const r = await this.#limited(this.#device.transferOut(this.#at.out, part));
			if (r.status !== "ok")
				throw new LinkError("The connection to the headset was lost.");
		}
	}

	#frame(bytes) {
		if (bytes.length !== FRAME)
			return null;
		const v = new DataView(bytes.buffer, bytes.byteOffset), [magic, type, length, zero] = [0, 4, 8, 12].map(i => v.getUint32(i, true));
		return magic === MAGIC && type >= OK && type <= DATA && !zero && length <= (type === DATA ? DATA_MAX : TEXT_MAX) ? { type, length } : null;
	}

	async #receive() {
		const f = this.#frame(await this.#in(FRAME)), bytes = f?.length ? await this.#in(f.length) : new Uint8Array();
		if (!f || bytes.length !== f.length)
			throw new LinkError("The headset's answer makes no sense. Unplug it and try again.");
		return { type: f.type, bytes };
	}

	async #hello() {
		const nonce = Array.from(crypto.getRandomValues(new Uint8Array(8)), b => b.toString(16).padStart(2, "0")).join("");
		await this.#reset();
		await this.#send(REQUEST, new TextEncoder().encode(`hello 1 ${nonce}`));
		for (let i = 0; i < 64; i++) {	// what an interrupted transfer has left on the way comes first
			const f = this.#frame((await this.#in(1024)).slice(-FRAME));
			if (!f || f.type === DATA || !f.length)
				continue;
			const text = ascii(await this.#in(f.length));
			if (f.type === ERR)
				throw new Refused(text.replace(`${nonce} `, ""));
			if (f.type !== OK || !text.startsWith(`${nonce} oqvr-usb 1 `))
				continue;
			const words = text.split(" ");
			this.#token = words[3];
			this.facts = Object.fromEntries(words.slice(4).map(w => w.split("=")));
			return;
		}
		throw new LinkError("The headset's answer makes no sense. Unplug it and try again.");
	}

	// One request; resolves to the text of the answer.
	//   source: a Blob the headset takes data from       sent(n): so many bytes of it are with the headset
	//   sink(bytes): takes data from the headset
	//   sum(n, sha256): the hash of a read's piece n     signal: an AbortSignal
	// What fails here ends the request in the headset too.
	async request(words, { source, sent = () => {}, sink, sum = () => {}, signal } = {}) {
		if (this.#busy)
			throw new LinkError("The headset is busy with something else.");
		this.#busy = true;
		let answered = false, at = 0;
		try {
			await this.#send(REQUEST, new TextEncoder().encode([this.#token, ...words].join(" ")));
			for (;;) {
				signal?.throwIfAborted();
				const { type, bytes } = await this.#receive();
				if (type === DATA) {
					if (!sink)
						throw new LinkError("The headset sent data nobody asked for.");
					await sink(bytes);
					continue;
				}
				const text = ascii(bytes);
				answered = type === OK || type === ERR;
				if (type === OK)
					return text;
				if (type === ERR)
					throw new Refused(text);
				const [word, value, ...rest] = text.split(" ");
				if (word === "sum")
					sum(Number(value), rest[0]);
				if (word === "send") {
					const n = Number(value);
					if (!source || !(n > 0 && n <= DATA_MAX && at + n <= source.size))
						throw new LinkError("The headset asked for more than there is.");
					await this.#send(DATA, new Uint8Array(await source.slice(at, at + n).arrayBuffer()));
					sent(at += n);
				}
			}
		} catch (e) {
			if (!answered && this.#device.opened)
				await this.#hello().catch(() => {});	// unplugged, or busy with a write: the next request says so
			throw e;
		} finally {
			this.#busy = false;
		}
	}
}
