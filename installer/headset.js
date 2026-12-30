// SPDX-License-Identifier: GPL-3.0-or-later
// What the page asks a headset in fastboot mode, and whether an installation could start on it.
import { MODEL } from "./image.js";

export const VARIABLES = ["product", "unlocked", "battery-soc-ok", "battery-voltage"];

export async function readVariables(fastboot) {
	const vars = {};
	for (const name of VARIABLES)
		vars[name] = await fastboot.getvar(name);
	return vars;
}

// [{what, found, ok, help}]. An installation needs every line ok; a variable the headset does not have is not ok.
export function judge(vars) {
	const line = (what, name, wanted, help) =>
		({ what, found: vars[name] ?? "not reported", ok: vars[name] === wanted, help });
	const battery = line("Battery charged enough", "battery-soc-ok", "yes",
		"Charge the headset in Android first. If it switches off while it is being written, it may not start again.");
	if (vars["battery-voltage"])
		battery.found += ` (${vars["battery-voltage"]} mV)`;
	return [
		line("Model", "product", MODEL, "This page is for the Meta Quest 2 only."),
		line("Bootloader unlocked", "unlocked", "yes",
			"This page installs only on headsets that are already unlocked. On others, use the app."),
		battery,
	];
}
