// SPDX-License-Identifier: GPL-3.0-or-later
// Checks a system image. tools/system-image.py makes them, describes the layout and does the same check.

export const MODEL = "hollywood";
const BLOCK = 4096, MANIFEST_MAX = 60 << 10, PARTS_AT = 1 << 20;
const SECOND_AT = 128 << 10, SECOND_LEN = 32 << 10;	// room for a second signature, which this page does not check
const SLOT = 2 ** 30;	// a system partition; a larger image would be written over what lies behind it
const ROLES = ["kernel", "dtb", "initramfs", "loaders", "rootfs"];	// exactly one part of each
const VERSION = /^\d{1,4}\.\d{1,4}\.\d{1,4}(-pre\d{1,6})?$/;
const NAME = /^\w[\w.+-]*(\/\w[\w.+-]*)*$/;

export class BadImage extends Error {}

const need = (ok, why) => { if (!ok) throw new BadImage(why); };
const zeros = bytes => bytes.every(b => b === 0);
const hex = buffer => Array.from(new Uint8Array(buffer), b => b.toString(16).padStart(2, "0")).join("");

export function importKey(base64) {
	const der = Uint8Array.from(atob(base64), c => c.charCodeAt(0));
	return crypto.subtle.importKey("spki", der, "Ed25519", false, ["verify"]);
}

async function readManifest(file, key) {
	const head = new Uint8Array(await file.slice(0, PARTS_AT).arrayBuffer());
	need(new TextDecoder().decode(head.subarray(0, 8)) === "OQVRSYS1", "This file is not a system image.");
	need(file.size <= SLOT, `The file has ${file.size} bytes, more than the headset's system partition (${SLOT}).`);
	need(head.length === PARTS_AT, "The file is damaged or incomplete.");
	const n = new DataView(head.buffer).getUint32(8, true);
	need(n > 0 && n <= MANIFEST_MAX, "The file is damaged.");
	const manifest = head.subarray(BLOCK, BLOCK + n);
	need(await crypto.subtle.verify("Ed25519", key, head.subarray(16, 80), manifest),
		"The signature does not fit: the file is damaged, or it does not come from this project.");
	need(zeros(head.subarray(12, 16)) && zeros(head.subarray(80, BLOCK)) && zeros(head.subarray(BLOCK + n, SECOND_AT))
		&& zeros(head.subarray(SECOND_AT + SECOND_LEN)), "The file is damaged: there is data outside the signature.");
	const second = new DataView(head.buffer, SECOND_AT, SECOND_LEN);
	const algorithm = second.getUint32(0, true), length = second.getUint32(4, true);
	need((algorithm === 0) === (length === 0) && length <= SECOND_LEN - 8
		&& zeros(head.subarray(SECOND_AT + 8 + length, SECOND_AT + SECOND_LEN)), "The file is damaged: its second signature does not fit its place.");
	const m = JSON.parse(new TextDecoder().decode(manifest));
	need(m.format === "oqvr-system" && m.format_version === 1, "This image needs a newer version of this page.");
	need(m.model === MODEL, `This image is for another headset (${m.model}, not ${MODEL}).`);
	need(m.size === file.size, `The file is incomplete: ${file.size} bytes of ${m.size}.`);
	need(VERSION.test(m.version), "The image has no usable version.");
	return m;
}

function checkPlaces(m) {
	let end = PARTS_AT;
	const names = new Set();
	for (const p of m.parts) {
		need(NAME.test(p.name) && !names.has(p.name) && /^[0-9a-f]{64}$/.test(p.sha256)
			&& Number.isSafeInteger(p.offset) && Number.isSafeInteger(p.length) && p.length > 0
			&& p.offset % BLOCK === 0 && p.offset >= end && p.offset < end + BLOCK, `The part ${p.name} is out of place.`);
		names.add(p.name);
		end = p.offset + p.length;
	}
	need(Math.ceil(end / BLOCK) * BLOCK === m.size, "The image's parts do not fill it.");
	for (const role of ROLES)
		need(m.parts.filter(p => p.role === role).length === 1, `The image needs exactly one ${role}.`);
}

// The manifest of a good image. Throws BadImage with a sentence for the user. progress(done, all) counts bytes.
export async function checkImage(file, key, progress = () => {}) {
	const m = await readManifest(file, key);
	let end = PARTS_AT;
	try {
		checkPlaces(m);
	} catch (e) {
		throw e instanceof BadImage ? e : new BadImage(`The image's manifest is malformed (${e.message}).`);
	}
	for (const p of [...m.parts, { offset: m.size, length: 0 }]) {
		need(zeros(new Uint8Array(await file.slice(end, p.offset).arrayBuffer())), "The file is damaged: data between its parts.");
		end = p.offset + p.length;
		if (!p.length)
			break;
		const sum = hex(await crypto.subtle.digest("SHA-256", await file.slice(p.offset, end).arrayBuffer()));
		need(sum === p.sha256, `The file is damaged: ${p.name} has sha256 ${sum.slice(0, 12)}, expected ${p.sha256.slice(0, 12)}.`);
		progress(end, m.size);
	}
	return m;
}
