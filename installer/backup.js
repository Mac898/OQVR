// SPDX-License-Identifier: GPL-3.0-or-later
// Saves the headset's storage into a folder on the PC while it arrives. The folder is that of tools/headset-backup.py: a
// file for each region, and the headset's own list with the files' hashes, called "list" once everything is there.
//
// Until then the list is "list.part", and a file without a hash in it may be only a beginning. Going on is safe: the headset
// reads every region anew and gives the hash of each piece, and what is not the same on this PC is asked for again. A
// complete backup is never changed.
const BLOCK = 4096, PIECE = 4 << 20;	// what the headset gives a hash for; written to the disk at once
const MADE = /^made (\d{4}-\d\d-\d\d)$/;	// the day it was completed. Older backups have none
const TRIES = 4;	// more, and something changes the storage while it is read

export class BadBackup extends Error {}

const need = (ok, why) => { if (!ok) throw new BadBackup(why); };

// The day a backup was made, for the person who is about to put it back: the headset cannot check it
export const madeOn = text => text.split("\n")[2]?.match(MADE)?.[1] ?? "date unknown";

// {headset, regions: [{id, line, file, size, sha256}]}. Every block of every unit is in it once, or this throws.
export function parseList(text) {
	const lines = text.split("\n"), end = new Map(), at = new Map(), regions = [];
	const headset = lines[1]?.match(/^headset (\S{1,63})$/)?.[1];
	need(lines[0] === "oqvr-backup 1" && headset && lines.at(-1) === "end", "The list of partitions makes no sense.");
	for (const line of lines.slice(MADE.test(lines[2]) ? 3 : 2, -1)) {
		const u = line.match(/^unit (\d) blocks (\d{1,12}) table (none|[0-9a-f]{64})$/);
		const r = line.match(/^(region|skip) (\d) ([A-Za-z0-9_-]{1,47}) (\d{1,12}) (\d{1,12})(?: ([0-9a-f]{64}))?$/);
		need(u && !end.has(u[1]) || r, "The list of partitions makes no sense.");
		if (u) {
			end.set(u[1], Number(u[2]));
			at.set(u[1], 0);
			continue;
		}
		const [, kind, unit, name, start, count, sha256] = r;
		need(at.get(unit) === Number(start) && Number(count) > 0, "The list of partitions has a hole.");
		need(kind === "region" || /^p\d\d-(userdata|oqvr_(sys1|sys2|state))$/.test(name), `The list of partitions leaves out ${name}.`);
		at.set(unit, Number(start) + Number(count));
		if (kind === "region")
			regions.push({ id: `${unit}/${name}`, line: line.split(" ").slice(0, 5).join(" "), file: `unit${unit}-${name}.img`, size: Number(count) * BLOCK, sha256 });
	}
	need(end.has("0") && [...end].every(([unit, n]) => at.get(unit) === n), "The list of partitions is incomplete.");
	need(new Set(regions.map(r => r.id)).size === regions.length, "The list of partitions names one twice.");
	return { headset, regions };
}

// null if there is none
export async function open(dir, name) {
	try {
		return await (await dir.getFileHandle(name)).getFile();
	} catch (e) {
		if (e.name === "NotFoundError")
			return null;
		throw e;
	}
}

// A file has its new content only after close(): what is cut off leaves the old one, or an empty one.
async function save(dir, name, text) {
	const out = await (await dir.getFileHandle(name, { create: true })).createWritable();
	await out.write(text);
	await out.close();
}

// The page's policy lets no text become a script's address; this one address is the exception, and nobody can change it
const HASHER = (() => {
	const url = String(new URL("sha256.js", import.meta.url));
	return globalThis.trustedTypes?.createPolicy("sha256", { createScriptURL: () => url }).createScriptURL("") ?? url;
})();

const hex = buffer => Array.from(new Uint8Array(buffer), b => b.toString(16).padStart(2, "0")).join("");

// The first and the last piece of the file that is not what the headset has, or null
async function wrongPieces(dir, { file, size }, sums, signal) {
	const f = await open(dir, file);
	let first = -1, last = -1;
	for (let n = 0; n * PIECE < size; n++) {
		signal?.throwIfAborted();
		const part = await f?.slice(n * PIECE, Math.min((n + 1) * PIECE, size)).arrayBuffer();
		if (!part || hex(await crypto.subtle.digest("SHA-256", part)) !== sums[n]) {
			first = first < 0 ? n : first;
			last = n;
		}
	}
	if (last < 0 && f?.size !== size)	// too long: its end is written again
		first = last = Math.ceil(size / PIECE) - 1;
	return last < 0 ? null : { first, last };
}

// The hash of a whole file. The browser's own needs all of it in memory, so this one runs beside the next transfer
async function hashFile(dir, { file }) {
	const f = await open(dir, file), worker = new Worker(HASHER, { type: "module" });
	try {
		return await new Promise((resolve, reject) => {
			worker.onmessage = ({ data }) => data.error ? reject(new BadBackup(`${file} could not be read (${data.error}).`)) : resolve(data.hash);
			worker.onerror = () => reject(new BadBackup(`${file} could not be checked.`));
			worker.postMessage(f);
		});
	} finally {
		worker.terminate();
	}
}

// The headset's list with the hashes there are
function withSums(text, regions) {
	const sums = new Map(regions.filter(r => r.sha256).map(r => [r.line, r.sha256]));
	return text.split("\n").map(l => sums.has(l) ? `${l} ${sums.get(l)}` : l).join("\n");
}

// Takes over what an earlier try has left in the folder; true if that is a complete backup.
async function begin(dir, text, now) {
	for (const name of ["list", "list.part"]) {
		const file = await open(dir, name), old = file && (await file.text()).replace(/\n$/, "");
		if (!old)
			continue;
		const had = parseList(old);
		need(had.headset === now.headset, "This folder holds the backup of another headset. Choose an empty folder.");
		for (const r of now.regions)
			r.sha256 = had.regions.find(h => h.line === r.line)?.sha256;
		need(name !== "list" || withSums(text, now.regions) === old.split("\n").filter((l, i) => i !== 2 || !MADE.test(l)).join("\n"),
			"The headset has changed since this backup. Keep it, and choose an empty folder for a new one.");
		return name === "list";
	}
	for await (const name of dir.keys())
		need(name === "list.part", "This folder is not empty. Choose an empty folder, or the one of a backup that was cut short.");
	return false;
}

// One pass over a region: its bytes from..to go into the file. What has come is kept if it is cut off.
async function pass(link, dir, r, from, to, options, progress) {
	const sums = [], pieces = Math.ceil(r.size / PIECE), sum = (n, hash) => { sums[n] = hash; if (n * PIECE < from) progress(n * PIECE, true); };
	const words = ["read", r.id, from, to];
	let out = null, answer;
	if (from < to) {
		out = await (await dir.getFileHandle(r.file, { create: true })).createWritable({ keepExistingData: true });
		await out.seek(from);
	}
	const buffer = new Uint8Array(PIECE);
	let held = 0, at = from;
	const flush = async () => {
		await out.write(buffer.slice(0, held));
		held = 0;
	};
	try {
		answer = await link.request(words, { ...options, sum, sink: async bytes => {
			if (held + bytes.length > PIECE)
				await flush();
			buffer.set(bytes, held);
			held += bytes.length;
			progress(at += bytes.length);
		} });
	} catch (e) {
		await (async () => {
			if (at > from)
				await flush();
			await out?.close();
		})().catch(() => out.abort().catch(() => {}));	// a full disk: as it was before
		throw e;
	}
	if (out) {
		await flush();
		if (to === r.size)
			await out.truncate(to);
		await out.close();
	}
	const [size, sha256] = answer.split(" ");
	need(Number(size) === r.size && /^[0-9a-f]{64}$/.test(sha256) && sums.filter(Boolean).length === pieces, `${r.id} came incomplete.`);
	return { sums, sha256 };
}

// Until every piece of the file is what one and the same pass has found on the headset. Resolves to that pass's hash.
async function fetchRegion(link, dir, r, complete, options, progress) {
	const f = await open(dir, r.file), damaged = `${r.file} in this folder is damaged. Keep the folder, and choose an empty one for a new backup.`;
	need(!complete || f?.size === r.size, damaged);	// a finished backup is never written to
	let from = f?.size >= r.size ? r.size : Math.floor((f?.size ?? 0) / PIECE) * PIECE, to = r.size;
	for (let i = 0; i < TRIES; i++) {
		const { sums, sha256 } = await pass(link, dir, r, from, to, options, progress), wrong = await wrongPieces(dir, r, sums, options.signal);
		if (!wrong && !(complete && sha256 !== r.sha256))
			return sha256;
		need(!complete || sha256 !== r.sha256, damaged);
		need(!complete, `${r.id} is no longer the same as in this backup. Keep it, and choose an empty folder for a new one.`);
		from = wrong.first * PIECE;
		to = Math.min((wrong.last + 1) * PIECE, r.size);
	}
	throw new BadBackup(`${r.id} is not the same on this PC as in the headset. Try again.`);
}

// progress({done, total, id, checking}). Resolves only when "list" is there: a complete backup of the headset as it is.
export async function backup(link, dir, { progress = () => {}, signal } = {}) {
	const text = await link.request(["list"], { signal }), now = parseList(text), options = { signal };
	const complete = await begin(dir, text, now), total = now.regions.reduce((n, r) => n + r.size, 0), checks = [];
	const keep = () => save(dir, "list.part", `${withSums(text, now.regions)}\n`);
	let before = 0, bad = null;
	if (!complete)
		await keep();	// from here on the folder is known as a backup that is not complete
	for (const r of now.regions) {
		const sha256 = await fetchRegion(link, dir, r, complete, options, (at, checking = false) =>
			progress({ done: before + at, total, id: r.id, checking }));
		if (r.sha256 !== sha256) {
			r.sha256 = null;
			checks.push(hashFile(dir, r).then(async hash => {
				need(hash === sha256, `${r.id} is not the same on this PC as in the headset. Try again.`);
				r.sha256 = sha256;
			}).catch(e => { bad ??= e; }));
		}
		if (bad)
			throw bad;
		before += r.size;
		if (!complete)
			await keep();
	}
	if (!complete) {
		progress({ done: total, total, id: "", checking: true });
		await Promise.all(checks);
		if (bad)
			throw bad;
		const lines = withSums(text, now.regions).split("\n"), d = new Date();
		lines.splice(2, 0, `made ${[d.getFullYear(), d.getMonth() + 1, d.getDate()].map(n => String(n).padStart(2, "0")).join("-")}`);
		await save(dir, "list", `${lines.join("\n")}\n`);
		await dir.removeEntry("list.part");
	}
	return { files: now.regions.length, bytes: total };
}
