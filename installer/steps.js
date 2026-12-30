// SPDX-License-Identifier: GPL-3.0-or-later
// The installation, as shown to the user. None of its steps is written: each one stops the installation where it stands.

export class NotBuilt extends Error {}

const step = (title, text, writes, cut) =>
	({ title, text, writes, cut, run: async () => { throw new NotBuilt(`"${title}" is not built yet. Nothing was sent to the headset.`); } });

export const STEPS = [
	step("Start the installer",
		"The headset starts a small system from its memory. The browser then asks for the headset a second time.",
		"nothing", "Restart the headset: Android starts as before."),
	step("Back up the headset to this PC",
		"Everything but your own data, about 7 GB, checked on both sides. Keep it: parts of it exist only on your headset. "
		+ "It is private, so do not give it to anyone. Without a complete backup nothing is installed.",
		"this PC", "Restart the headset: Android starts as before."),
	step("Make room",
		"Android's storage gets smaller and Linux gets its own. This erases everything you have in Android.",
		"the headset", "The headset may not start Android until the backup's partition table is put back."),
	step("Write the system",
		"The headset checks the signature itself, writes the system into its own partition, and reads it back.",
		"the headset", "Android is not touched. Start the installation again."),
	step("Start Android once",
		"Android sets up its smaller storage. This shows that it still works before Linux is added to the start.",
		"the headset", "Android's own recovery is still there to repair it."),
	step("Add Linux to the start",
		"A small starter takes the place of Android's recovery.",
		"the headset", "Android still starts. Do this step again."),
];

// Runs the steps in order and stops at the first that fails. started(index) is called before each.
export async function install(started) {
	for (const [i, s] of STEPS.entries()) {
		started(i);
		await s.run();
	}
}
