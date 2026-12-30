// SPDX-License-Identifier: GPL-3.0-or-later
import { BadBackup } from "./backup.js";
import { Fastboot, FastbootError, FASTBOOT } from "./fastboot.js";
import { judge, readVariables } from "./headset.js";
import { BadImage, checkImage, importKey } from "./image.js";
import { fetchImage, readList } from "./images.js";
import { INTERFACE, Link, LinkError, Refused } from "./link.js";
import { RELEASE_KEY } from "./release-key.js";
import { confirmation, install, NotBuilt, REPAIR, REST, RESTORE, savedTable, STEPS, storage, UPDATE } from "./steps.js";

const $ = id => document.getElementById(id);
const ready = { headset: null, link: null, storage: null, image: null };	// the USB device; our program on it; {file, manifest} that passed
let imageRun = 0, running = null, steps = STEPS, versions = [];

function say(id, text, kind = "") {
	$(id).textContent = text;
	$(id).className = kind;
}

function element(tag, text, kind = "") {
	const e = document.createElement(tag);
	e.textContent = text;
	e.className = kind;
	return e;
}

function update() {
	$("start").disabled = !!running || !ready.headset || !(ready.image || [REPAIR, RESTORE].includes(steps));
	for (const id of ["connect", "image", "online", "download", "versions", "size", "key-save"])
		$(id).disabled = !!running;
	$("stop").hidden = !running;
	$("key").hidden = ready.link?.facts["recovery-key"] !== "waiting";
	$("room").hidden = steps !== STEPS || !ready.storage;
}

function showSteps() {
	steps = ready.link?.facts.role === "system" ? UPDATE : { installed: REST, repair: REPAIR, unreadable: RESTORE }[ready.storage?.state] ?? STEPS;
	$("size").replaceChildren(...(ready.storage?.sizes ?? []).map(({ size, android }) => Object.assign(
		element("option", `${size === "max" ? "The most that fits" : `${size} GB`}, leaves ${android} GB for Android`), { value: size, selected: size === "40" })));
	$("steps").replaceChildren(...steps.map(s => {
		const li = element("li", "");
		li.append(element("strong", s.title), element("div", s.text), element("small", `Writes to: ${s.writes}.`),
			element("small", `If it is interrupted: ${s.cut}`));
		return li;
	}));
}

async function browserProblem() {
	if (/Android/.test(navigator.userAgent))
		return "This page needs a PC with Windows, Linux or macOS.";
	if (!window.isSecureContext)
		return "This page works over HTTPS only.";
	if (!navigator.usb)
		return "This browser cannot reach USB devices. Use Chrome or Edge on a PC.";
	try {
		await crypto.subtle.generateKey("Ed25519", false, ["sign", "verify"]);
	} catch {
		return "This browser is too old to check signatures. Update it.";
	}
	return null;
}

function usbProblem(e) {
	if (e instanceof FastbootError || e instanceof LinkError)
		return e.message;
	const linux = /Linux/.test(navigator.userAgent)
		? " On Linux your user needs access to the device (a udev rule), and a browser from Snap or Flatpak may not reach it." : "";
	return `The headset could not be read (${e.message}). Close other programs that use it, unplug it and try again.${linux}`;
}

const isOurs = device => device.configurations.some(c => c.interfaces.some(({ alternates: [a] }) => a.interfaceClass === INTERFACE.classCode
	&& a.interfaceSubclass === INTERFACE.subclassCode && a.interfaceProtocol === INTERFACE.protocolCode));

async function connectOurs(device) {
	const link = new Link(device);
	let s = null;
	try {
		await link.open();
		if (link.facts.role === "installer") {
			s = await storage(link);
			if (!["stock", "installed", "repair", "unreadable"].includes(s.state))
				throw new LinkError(`The headset's partitions are not as expected, so nothing can be installed (${s.why || s.state}).`);
		}
	} catch (e) {
		await link.close().catch(() => {});
		throw e;
	}
	Object.assign(ready, { link, headset: device, storage: s });
	const { role, version } = link.facts;
	say("headset-status", role !== "installer" ? `OQVR ${version ?? ""} is running.` : { stock: "The installer is running.",
		installed: "The installer is running. Linux has its storage already.",
		repair: "The headset's partition table was cut off while it was written. Press Start to repair it.",
		unreadable: "The headset's partition table cannot be read. Press Start and choose its backup." }[s.state], "good");
}

async function connect() {
	let device, fastboot;
	await ready.link?.close().catch(() => {});
	ready.headset = ready.link = ready.storage = null;
	update();
	$("headset-lines").replaceChildren();
	say("headset-status", "");
	say("key-status", "");
	try {
		device = await navigator.usb.requestDevice({ filters: [FASTBOOT, INTERFACE] });
	} catch (e) {
		return say("headset-status", e.name === "NotFoundError"
			? "No headset chosen. If the list was empty, the headset is not in fastboot mode, or the cable carries no data."
			: usbProblem(e), "bad");
	}
	$("connect").disabled = true;
	say("headset-status", "Reading ...");
	try {
		if (isOurs(device))
			return await connectOurs(device);
		fastboot = new Fastboot(device);
		await fastboot.open();
		const lines = judge(await readVariables(fastboot));
		$("headset-lines").replaceChildren(...lines.map(l =>
			element("li", `${l.what}: ${l.found}${l.ok ? "" : `. ${l.help}`}`, l.ok ? "good" : "bad")));
		const ok = lines.every(l => l.ok);
		if (ok)
			ready.headset = device;
		say("headset-status", ok ? "This headset is ready." : "Nothing can be installed on this headset as it is. Nothing was changed.",
			ok ? "good" : "bad");
	} catch (e) {
		say("headset-status", usbProblem(e), "bad");
	} finally {
		await fastboot?.close().catch(() => {});	// unplugged: already closed
		showSteps();
		update();
	}
}

// To the file the user names, and nowhere else: not shown, not kept
async function saveKey() {
	const link = ready.link, report = (...a) => say("key-status", ...a);
	let file, out;
	report("");
	try {
		file = await showSaveFilePicker({ id: "oqvr-key", startIn: "documents", suggestedName: "oqvr-recovery-key.txt" });
	} catch (e) {
		return e.name === "AbortError" ? undefined : report(e.message, "bad");
	}
	running = new AbortController();
	update();
	try {
		out = await file.createWritable();
		const key = await link.request(["recovery-key"]);
		if (!/^\d{24}$/.test(key))
			throw new LinkError("The headset's answer makes no sense. Try again.");
		await out.write(`OQVR recovery key: ${key.match(/.{4}/g).join(" ")}\n`);
		await out.close();
		report("Saved. Now go on in the headset.", "good");
	} catch (e) {
		await out?.abort().catch(() => {});
		if (!(await file.getFile().catch(() => null))?.size)	// the browser made it, empty
			await file.remove?.().catch(() => {});
		report(`Not saved. ${problem(e)}`, "bad");
		if (e instanceof Refused)
			delete link.facts["recovery-key"];
	} finally {
		running = null;
		update();
	}
}

async function pickImage() {
	const run = ++imageRun, file = $("image").files[0];
	const report = (...a) => { if (run === imageRun) say("image-status", ...a); };	// not for a file no longer chosen
	ready.image = null;
	update();
	if (!file)
		return report("");
	if (!RELEASE_KEY)
		return report("This page has no release key yet, so it cannot accept an image.", "bad");
	try {
		report("Checking ...");
		const m = await checkImage(file, await importKey(RELEASE_KEY),
			(done, all) => report(`Checking ... ${Math.floor(100 * done / all)} %`));
		if (run !== imageRun)
			return;
		goodImage(file, m);
	} catch (e) {
		report(e instanceof BadImage ? e.message : `The file could not be checked (${e.message}).`, "bad");
	}
	update();
}

function goodImage(file, manifest) {
	ready.image = { file, manifest };
	say("image-status", `OQVR ${manifest.version}, release ${manifest.release}: the signature and all ${manifest.parts.length} parts are good.`, "good");
}

async function lookOnline() {
	const run = ++imageRun, report = (...a) => { if (run === imageRun) say("image-status", ...a); };
	$("versions").hidden = $("download").hidden = true;
	if (!RELEASE_KEY)
		return report("This page has no release key yet, so it cannot accept an image.", "bad");
	report("Looking ...");
	try {
		const list = await readList(await importKey(RELEASE_KEY));
		versions = list.images;
		$("versions").replaceChildren(...versions.map((v, i) =>
			Object.assign(element("option", `${v.version}, ${Math.round(v.size / 1e6)} MB`), { value: i })));
		$("versions").hidden = $("download").hidden = false;
		report(`The list is of ${list.issued}.`);
	} catch (e) {
		report(e.message, "bad");
	}
}

async function download() {
	const run = ++imageRun, report = (...a) => { if (run === imageRun) say("image-status", ...a); };
	$("image").value = "";
	ready.image = null;
	update();
	try {
		const got = await fetchImage(versions[$("versions").value], await importKey(RELEASE_KEY),
			(done, all) => report(`Downloading ... ${Math.floor(100 * done / all)} %`));
		if (run === imageRun)
			goodImage(got.file, got.manifest);
	} catch (e) {
		report(e.message, "bad");
	}
	update();
}

// Whether the user agrees. It resolves with the click, so the browser still lets the page open the folder dialog after it
function agreed({ title, lines, yes }) {
	$("confirm-title").textContent = title;
	$("confirm-lines").replaceChildren(...lines.map(l => element("li", l)));
	$("confirm-yes").textContent = yes;
	$("confirm").showModal();
	return new Promise(done => {
		$("confirm-yes").onclick = () => { done(true); $("confirm").close(); };
		$("confirm-no").onclick = () => $("confirm").close();
		$("confirm").onclose = () => done(false);	// also Escape, and a headset that was unplugged
	});
}

function problem(e) {
	if (e.name === "QuotaExceededError")
		return "The disk is full. Make room and start again with the same folder.";
	const known = [LinkError, BadBackup, BadImage, NotBuilt].some(c => e instanceof c);
	return known ? e.message : `Stopped by an error: ${e.message}`;
}

async function start() {
	const items = [...$("steps").children], stop = new AbortController();
	const ctx = { link: ready.link, image: ready.image, storage: ready.storage, size: $("size").value, signal: stop.signal, tell: t => say("start-status", t) };
	say("start-status", "");
	const pick = async (mode, none) => {	// the browser shows this only right after a click
		try {
			ctx.folder = await showDirectoryPicker({ id: "oqvr-backup", mode });
		} catch (e) {
			throw e.name === "AbortError" ? new BadBackup(none) : e;
		}
	};
	try {
		if (steps === RESTORE) {
			await pick("read", "Choose the folder of the backup.");
			ctx.saved = await savedTable(ctx.folder);
		}
		const text = confirmation(steps, ctx);
		if (text && !await agreed(text))
			return;
		if (steps === STEPS && ready.storage)
			await pick("readwrite", "Choose an empty folder for the backup.");
	} catch (e) {
		return say("start-status", problem(e), "bad");
	}
	if (ready.link !== ctx.link)
		return;
	running = stop;
	update();
	const awake = await navigator.wakeLock?.request("screen").catch(() => null);	// a sleeping PC may cut the connection
	try {
		await install(steps, ctx, i => {
			items.forEach((e, n) => e.classList.toggle("now", n === i));
			$("stop").disabled = steps[i].writes === "the headset";	// a write to the headset is not cut short
		});
		say("start-status", "Done.", "good");
	} catch (e) {
		say("start-status", stop.signal.aborted ? "Stopped. Start again with the same folder to go on." : problem(e), "bad");
		const now = ready.storage && await storage(ready.link).catch(() => null);
		if (now && now.state !== ready.storage?.state) {	// a write came through before: go on from there
			ready.storage = now;
			showSteps();
		}
	} finally {
		running = null;
		awake?.release();
		update();
	}
}

showSteps();
const unfit = await browserProblem();
if (unfit) {
	say("browser", unfit, "bad");
	$("browser").hidden = false;
} else {
	$("connect").addEventListener("click", connect);
	$("image").addEventListener("change", pickImage);
	$("online").addEventListener("click", lookOnline);
	$("download").addEventListener("click", download);
	$("start").addEventListener("click", start);
	$("key-save").addEventListener("click", saveKey);
	$("stop").addEventListener("click", () => running?.abort());
	addEventListener("beforeunload", e => { if (running) e.preventDefault(); });
	navigator.usb.addEventListener("disconnect", e => {
		if (e.device !== ready.headset)
			return;
		ready.headset = ready.link = ready.storage = null;
		$("confirm").close();
		$("headset-lines").replaceChildren();
		say("headset-status", "The headset was unplugged.", "bad");
		update();
	});
	$("main").hidden = false;
	pickImage();	// a reload may keep the chosen file
}
