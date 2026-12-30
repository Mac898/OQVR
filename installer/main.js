// SPDX-License-Identifier: GPL-3.0-or-later
import { Fastboot, FastbootError, FASTBOOT } from "./fastboot.js";
import { judge, readVariables } from "./headset.js";
import { BadImage, checkImage, importKey } from "./image.js";
import { RELEASE_KEY } from "./release-key.js";
import { install, STEPS } from "./steps.js";

const $ = id => document.getElementById(id);
const ready = { headset: null, image: null };	// the USB device and the manifest that passed
let imageRun = 0;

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
	$("start").disabled = !(ready.headset && ready.image);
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
	if (e instanceof FastbootError)
		return e.message;
	const linux = /Linux/.test(navigator.userAgent)
		? " On Linux your user needs access to the device (a udev rule), and a browser from Snap or Flatpak may not reach it." : "";
	return `The headset could not be read (${e.message}). Close other programs that use it, unplug it and try again.${linux}`;
}

async function connect() {
	let device, fastboot;
	ready.headset = null;
	update();
	$("headset-lines").replaceChildren();
	say("headset-status", "");
	try {
		device = await navigator.usb.requestDevice({ filters: [FASTBOOT] });
	} catch (e) {
		return say("headset-status", e.name === "NotFoundError"
			? "No headset chosen. If the list was empty, the headset is not in fastboot mode or the cable carries no data."
			: usbProblem(e), "bad");
	}
	$("connect").disabled = true;
	say("headset-status", "Reading ...");
	try {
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
		$("connect").disabled = false;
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
		ready.image = m;
		report(`OQVR ${m.version}, release ${m.release}: the signature and all ${m.parts.length} parts are good.`, "good");
	} catch (e) {
		report(e instanceof BadImage ? e.message : `The file could not be checked (${e.message}).`, "bad");
	}
	update();
}

async function start() {
	const items = [...$("steps").children];
	$("start").disabled = true;
	try {
		await install(i => items.forEach((e, n) => e.classList.toggle("now", n === i)));
	} catch (e) {
		say("start-status", e.message, "bad");
	}
	update();
}

$("steps").replaceChildren(...STEPS.map(s => {
	const li = element("li", "");
	li.append(element("strong", s.title), element("div", s.text), element("small", `Writes to: ${s.writes}.`),
		element("small", `If it is interrupted: ${s.cut}`));
	return li;
}));
const problem = await browserProblem();
if (problem) {
	say("browser", problem, "bad");
	$("browser").hidden = false;
} else {
	$("connect").addEventListener("click", connect);
	$("image").addEventListener("change", pickImage);
	$("start").addEventListener("click", start);
	navigator.usb.addEventListener("disconnect", e => {
		if (e.device !== ready.headset)
			return;
		ready.headset = null;
		$("headset-lines").replaceChildren();
		say("headset-status", "The headset was unplugged.", "bad");
		update();
	});
	$("main").hidden = false;
	pickImage();	// a reload may keep the chosen file
}
