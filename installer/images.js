// SPDX-License-Identifier: GPL-3.0-or-later
// The system images on the update server. tools/image-list.py makes the list, signed with the images' key.
//
// list.json.sigs holds {"signatures": [{algorithm, signature}]}, each over the bytes of list.json, in base64. There may be
// more than one, so that a second kind can be added: ed25519 is required, a kind this page does not know is ignored.
import { BadImage, checkImage, MODEL } from "./image.js";

export const SERVER = "https://updates-oqvr.mltech.au/system/";
const LIST_MAX = 64 << 10, SIGNATURES_MAX = 128 << 10;	// a post-quantum signature can have 50 KB
const IMAGE_MAX = 2 ** 30;	// a system partition; the page holds the image in memory

const need = (ok, why) => { if (!ok) throw new BadImage(why); };

// The file's bytes, `size` at most (exactly, if exact). progress(done, all)
async function get(name, size, exact, progress = () => {}) {
	let r;
	try {
		r = await fetch(SERVER + name, { cache: "no-store", credentials: "omit", redirect: "error" });
	} catch {
		throw new BadImage("The update server cannot be reached.");
	}
	need(r.ok, `The update server does not have ${name} (${r.status}).`);
	const parts = [];
	let done = 0;
	try {
		for await (const b of r.body) {
			need((done += b.length) <= size, `${name} is larger than it should be.`);
			parts.push(b);
			progress(done, size);
		}
	} catch (e) {
		throw e instanceof BadImage ? e : new BadImage("The download was interrupted. Try again.");
	}
	need(!exact || done === size, "The download is incomplete. Try again.");
	return new Blob(parts);
}

async function signed(key, bytes, file) {
	try {
		const { signatures } = JSON.parse(await file.text()), ours = signatures.filter(s => s.algorithm === "ed25519");
		return ours.length === 1 && await crypto.subtle.verify("Ed25519", key, Uint8Array.from(atob(ours[0].signature), c => c.charCodeAt(0)), bytes);
	} catch {
		return false;
	}
}

// {issued, images: [{version, file, size, sha256}]}, the newest first
export async function readList(key) {
	const [list, signatures] = await Promise.all([get("list.json", LIST_MAX), get("list.json.sigs", SIGNATURES_MAX)]);
	const bytes = await list.arrayBuffer();
	need(await signed(key, bytes, signatures), "The server's list is not signed by this project.");
	const m = JSON.parse(new TextDecoder().decode(bytes));
	need(m.format === "oqvr-images" && m.format_version === 1 && m.model === MODEL, "The server's list needs a newer version of this page.");
	need(/^\d{4}-\d\d-\d\d$/.test(m.issued) && m.images.length && m.images.every(i => typeof i.version === "string" && /^[\w.-]+\.img$/.test(i.file)
		&& Number.isSafeInteger(i.size) && i.size > 0 && i.size <= IMAGE_MAX && /^[0-9a-f]{64}$/.test(i.sha256)), "The server's list is malformed.");
	return m;
}

// Downloads one of them. {file, manifest}, checked as an image from the PC is, and the version the list promised
export async function fetchImage(entry, key, progress) {
	const file = await get(entry.file, entry.size, true, progress), manifest = await checkImage(file, key);
	need(manifest.version === entry.version, `The server sent ${manifest.version} instead of ${entry.version}.`);
	return { file, manifest };
}
