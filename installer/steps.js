// SPDX-License-Identifier: GPL-3.0-or-later
// The installation, as shown to the user. The steps that need fastboot are not written: they stop it where it stands. The
// others ask the program on the headset, which refuses to write as long as it was not built to.
import { backup, BadBackup, madeOn, open, parseList } from "./backup.js";
import { LinkError } from "./link.js";

export class NotBuilt extends Error {}

const step = (title, text, writes, cut, run) => ({ title, text, writes, cut, run });
const fastboot = title => async () => { throw new NotBuilt(`"${title}" is not built yet. Nothing was sent to the headset.`); };

function installer({ link }, role = "installer") {
	if (link?.facts.role !== role)
		throw new LinkError("Connect to the headset again.");
	return link;
}

// The headset's storage: {state: "stock" | "installed" | "repair" | "unreadable" | ..., why, table: what stands for this very table,
// sizes: [{size, android}] that fit, in GiB, headset: its name}
export async function storage(link) {
	const [, state, why = ""] = (await link.request(["table"])).match(/^state (\w+)(?:: (.*))?$/m) ?? [];
	if (state !== "stock")
		return { state, why, sizes: [] };
	const text = await link.request(["plan"]), table = text.match(/^table ([0-9a-f]{64})$/m)?.[1];
	const sizes = [...text.matchAll(/^size (\d{1,3}|max) android (\d{1,9}) MiB$/gm)].map(m => ({ size: m[1], android: Math.round(m[2] / 1024) }));
	if (!table)
		throw new LinkError("The headset's plan makes no sense.");
	return { state, table, sizes, headset: parseList(await link.request(["list"])).headset };
}

// What the partition table is put back from: {files, headset, made}
export async function savedTable(folder) {
	const files = await Promise.all(["list", "unit0-head.img", "unit0-tail.img"].map(name => open(folder, name)));
	if (files.includes(null))
		throw new BadBackup("This folder holds no complete backup.");
	const text = await files[0].text();
	return { files, headset: parseList(text.trimEnd()).headset, made: madeOn(text) };
}

const older = (a, b) => {
	const [x, y] = [a, b].map(v => v?.match(/^(\d+)\.(\d+)\.(\d+)(?:-pre(\d+))?$/)?.slice(1).map(n => Number(n ?? Infinity)));	// a test release comes before its release
	const at = x && y ? x.findIndex((n, i) => n !== y[i]) : -1;
	return at >= 0 && x[at] < y[at];
};

// What the user agrees to before the first step, once for all of them: {title, lines, yes}. null: nothing is lost
export function confirmation(steps, { link, image, storage, size, saved }) {
	const version = image?.manifest.version;
	if (steps === STEPS && storage) {
		const { android } = storage.sizes.find(s => s.size === size) ?? {};
		if (!android)
			throw new LinkError("This headset has no room for Linux.");
		return { title: `Install OQVR ${version} on this Quest 2?`, yes: "Erase Android's data and install", lines: [
			`Headset ${storage.headset}.`,
			"Everything you have in Android is erased: games, files, accounts and settings.",
			"Quest OS and the headset's calibration stay.",
			size === "max" ? `Android keeps ${android} GB of storage, Linux gets the rest.` : `Linux gets ${size} GB of storage, Android keeps ${android} GB.`,
			"First the headset is backed up to this PC, about 7 GB. This backup is the way back, so keep it. What you have in Android is not in it.",
			"Leave the cable in and the PC on until it is done."] };
	}
	if (steps === RESTORE)
		return { title: "Put the partition table back?", yes: "Put the table back", lines: [
			`Backup of ${saved.made}, headset ${saved.headset}.`,
			"If Quest OS was updated since, this table is out of date.",
			"If OQVR was installed since, it is lost, with everything in it.",
			"Leave the cable in until it is done."] };
	if (steps === UPDATE && older(version, link.facts.version))
		return { title: "Install an older version?", yes: `Install OQVR ${version}`, lines: [
			`OQVR ${link.facts.version} is running. ${version} is older.`,
			"Your apps and files stay. The older version may not know settings of the newer one.",
			"The version you have stays too, beside it.",
			"Leave the cable in and the PC on until it is done."] };
	return null;
}

const writeImage = role => async ctx => {
	const { image, tell } = ctx, size = image.file.size;
	await installer(ctx, role).request(["image", size], { source: image.file,
		sent: n => tell(n < size ? `Writing ... ${Math.floor(100 * n / size)} %` : "Checking what was written ...") });
};

// Each run() gets {link, image: {file, manifest}, folder, storage, size, tell(text), signal}, and for RESTORE saved.
export const STEPS = [
	step("Start the installer",
		"The headset starts a small system from its memory. The browser then asks for the headset a second time.",
		"nothing", "Restart the headset: Android starts as before.",
		async ctx => ctx.link ? installer(ctx) : fastboot("Start the installer")()),
	step("Back up the headset to this PC",
		"Everything but your own data, about 7 GB, checked on both sides. Keep it: parts of it exist only on your headset. "
		+ "It is private, so do not give it to anyone. Without a complete backup nothing is installed.",
		"this PC", "Start again and choose the same folder: it goes on where it stopped.",
		async ctx => backup(installer(ctx), ctx.folder, { signal: ctx.signal, progress: ({ done, total, id, checking }) =>
			ctx.tell(`${checking ? "Checking" : "Copying"} ${id} ... ${Math.floor(100 * done / total)} %`) })),
	step("Make room",
		"Android's storage gets smaller and Linux gets its own. This erases everything you have in Android.",
		"the headset", "The headset may not start Android. Start the installer again: this page then repairs it.",
		async ctx => {
			const { table } = ctx.storage;	// the one the user was shown: if it is another by now, the headset refuses
			await installer(ctx).request(["make-room", ctx.size, table]);
		}),
	step("Write the system",
		"The headset checks the signature itself, writes the system into its own partition, and reads it back.",
		"the headset", "Android is not touched. Start the installation again.", writeImage("installer")),
	step("Start Android once",
		"Android sets up its smaller storage. This shows that it still works before Linux is added to the start.",
		"the headset", "Android's own recovery is still there to repair it.",
		async ctx => installer(ctx).request(["restart", "android"])),
	step("Add Linux to the start",
		"A small starter takes the place of Android's recovery.",
		"the headset", "Android still starts. Do this step again.", fastboot("Add Linux to the start")),
];

// For a headset whose table was cut off while it was written
export const REPAIR = [
	step("Repair the partition table",
		"One of its two copies is damaged. The headset writes it again from the other one.",
		"the headset", "Start again.",
		async ctx => installer(ctx).request(["repair"])),
];

// For one of which neither copy can be read. The files only pass through: the headset compares them with the backup's list
// and its own name, and refuses anything else
export const RESTORE = [
	step("Put the partition table back",
		"Neither of its two copies can be read. The headset takes the one from its backup, and checks that it is its own.",
		"the headset", "Start again.",
		async ctx => {
			const [list, head, tail] = ctx.saved.files;
			await installer(ctx).request(["restore-table", list.size, head.size + tail.size], { source: new Blob(ctx.saved.files) });
		}),
];

// For one that has Linux's partitions already
export const REST = STEPS.slice(3);

// For one that runs Linux
export const UPDATE = [
	step("Write the new system",
		"It goes beside the one in use, which stays until the new one has started once.",
		"the headset", "The headset keeps the system it has. Start again.", writeImage("system")),
];

// Runs the steps in order and stops at the first that fails. started(index) is called before each.
export async function install(steps, ctx, started) {
	for (const [i, s] of steps.entries()) {
		started(i);
		await s.run(ctx);
	}
}
