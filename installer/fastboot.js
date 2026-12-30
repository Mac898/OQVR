// SPDX-License-Identifier: GPL-3.0-or-later
// Reads variables from a headset in fastboot mode over WebUSB. `getvar` is the only command this file can send.

export const FASTBOOT = { classCode: 0xff, subclassCode: 0x42, protocolCode: 0x03 };
const PACKET = 512;	// an answer is at most 256 bytes; a whole USB packet, so that none overflows
const ANSWERS = 64;	// INFO lines before the result

export class FastbootError extends Error {}

function findInterface(device) {
	for (const configuration of device.configurations)
		for (const { interfaceNumber, alternates } of configuration.interfaces)
			for (const a of alternates) {
				const end = direction => a.endpoints.find(e => e.type === "bulk" && e.direction === direction)?.endpointNumber;
				if (a.interfaceClass === FASTBOOT.classCode && a.interfaceSubclass === FASTBOOT.subclassCode
					&& a.interfaceProtocol === FASTBOOT.protocolCode && end("in") && end("out"))
					return { configuration: configuration.configurationValue, number: interfaceNumber, in: end("in"), out: end("out") };
			}
	throw new FastbootError("This device has no fastboot interface.");
}

export class Fastboot {
	#device;
	#at;
	#wait;

	constructor(device, wait = 5000) {
		this.#device = device;
		this.#at = findInterface(device);
		this.#wait = wait;
	}

	async open() {
		await this.#device.open();
		if (this.#device.configuration?.configurationValue !== this.#at.configuration)
			await this.#device.selectConfiguration(this.#at.configuration);
		await this.#device.claimInterface(this.#at.number);
	}

	async close() {
		if (this.#device.opened)
			await this.#device.close();
	}

	// WebUSB has no time limit of its own: without one a silent headset would hang the page.
	#limited(transfer) {
		let timer;
		const late = new Promise((_, reject) => {
			timer = setTimeout(() => reject(new FastbootError(`The headset did not answer for ${this.#wait / 1000} s.`)), this.#wait);
		});
		return Promise.race([transfer, late]).finally(() => clearTimeout(timer));
	}

	// The variable's value, or null if the bootloader does not know it.
	async getvar(name) {
		if (!/^[a-z-]{1,40}$/.test(name))
			throw new FastbootError(`${name} is not a variable's name.`);
		const sent = await this.#limited(this.#device.transferOut(this.#at.out, new TextEncoder().encode(`getvar:${name}`)));
		if (sent.status !== "ok")
			throw new FastbootError(`The headset refused the question for ${name} (${sent.status}).`);
		for (let i = 0; i < ANSWERS; i++) {
			const got = await this.#limited(this.#device.transferIn(this.#at.in, PACKET));
			if (got.status !== "ok")
				throw new FastbootError(`Reading ${name} failed (${got.status}).`);
			const text = new TextDecoder().decode(got.data);
			switch (text.slice(0, 4)) {
			case "OKAY": return text.slice(4).replace(/\0+$/, "").trim() || null;
			case "FAIL": return null;
			case "INFO": case "TEXT": continue;
			}
			throw new FastbootError(`The headset's answer for ${name} is not fastboot's.`);
		}
		throw new FastbootError(`The headset's answer for ${name} does not end.`);
	}
}
