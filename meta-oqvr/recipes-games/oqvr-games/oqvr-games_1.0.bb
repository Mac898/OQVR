# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "The games image's launcher (root image) and the programs its units run (games image)"
DESCRIPTION = "userspace/games: oqvr-games, its units and their sandbox in the root image, with the user oqvr-game \
(home on the app's read-write volume) and the image's mount point (oqvr-games); oqvr-games-run, steam-fetch (Valve's \
arm64 Steam client from Valve's update server, checked against its manifest), proton-fetch (the GE-Proton release, \
checked against proton.pin), game-settings and proton.pin (the release, size and sha256 of conf/distro/include/ \
oqvr-games.inc) in the games image (oqvr-games-root). No Steam, Proton or game file is part of it."
HOMEPAGE = "https://github.com/Mac898/OQVR"
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://oqvr-games;beginline=2;endline=2;md5=eb6d9f9bdbcd341cc34277a457d9862d"

FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/games:"
UNITS = "oqvr-games-image.service oqvr-games-xwayland.service oqvr-games-steam.service oqvr-games-fetch.service \
    oqvr-games-game.service oqvr-games-downloads.service oqvr-games-list.service oqvr-games-client.target"
PADS = "oqvr-games-steam.service oqvr-games-game.service"
SANDBOXED = "oqvr-games-xwayland.service oqvr-games-steam.service oqvr-games-fetch.service oqvr-games-game.service"
SRC_URI = "file://oqvr-games file://oqvr-games-list file://oqvr-games-run file://steam-fetch file://proton-fetch file://game-settings \
    file://oqvr-games-sandbox.conf file://oqvr-games-pad.conf file://70-oqvr-pad.rules ${@' '.join('file://' + u for u in d.getVar('UNITS').split())}"
S = "${UNPACKDIR}"

inherit allarch useradd features_check
REQUIRED_DISTRO_FEATURES = "systemd"

python () {
    if d.getVar('OQVR_GAMES') != '1':
        raise bb.parse.SkipRecipe('the games image is off (OQVR_GAMES != 1)')
}

# The games' user: no login and no password, its home on the read-write volume (made by `oqvr-games prepare`, not
# here: the root image's /home is read-only), the render group for the GPU's render node and nothing else.
USERADD_PACKAGES = "${PN}"
GROUPADD_PARAM:${PN} = "--system render; --system oqvr-pad"
USERADD_PARAM:${PN} = "--system --no-create-home --home-dir /home/oqvr-game --shell /sbin/nologin \
    --user-group --groups render oqvr-game"

do_configure[noexec] = "1"
do_compile[noexec] = "1"

do_install() {
	install -D -m 0755 ${S}/oqvr-games ${D}${bindir}/oqvr-games
	install -m 0755 ${S}/oqvr-games-list ${D}${bindir}/
	u=${D}${systemd_system_unitdir}
	install -d $u
	for f in ${UNITS}; do
		install -m 0644 ${S}/$f $u/
	done
	# Steam's games are read before the programs' list is made.
	install -d $u/oqvr-programs.service.wants
	ln -s ../oqvr-games-list.service $u/oqvr-programs.service.wants/
	for f in ${SANDBOXED}; do
		install -D -m 0644 ${S}/oqvr-games-sandbox.conf $u/$f.d/sandbox.conf
	done
	for f in ${PADS}; do
		install -m 0644 ${S}/oqvr-games-pad.conf $u/$f.d/pad.conf
	done
	install -D -m 0644 ${S}/70-oqvr-pad.rules ${D}${nonarch_base_libdir}/udev/rules.d/70-oqvr-pad.rules
	# The image's mount point (the root is read-only).
	install -d -m 0755 ${D}/opt/oqvr-games

	# The games image's side.
	l=${D}${libexecdir}/oqvr-games
	install -d $l
	install -m 0755 ${S}/oqvr-games-run ${S}/steam-fetch ${S}/proton-fetch ${S}/game-settings $l/
	install -d ${D}${datadir}/oqvr-games
	printf 'name=%s\ndir=%s\nurl=%s\nsize=%s\nsha256=%s\n' "${OQVR_GAMES_PROTON_TAG}" "${OQVR_GAMES_PROTON_DIR}" \
		"${OQVR_GAMES_PROTON_URL}" "${OQVR_GAMES_PROTON_SIZE}" "${OQVR_GAMES_PROTON_SHA256}" \
		> ${D}${datadir}/oqvr-games/proton.pin
	chmod 0644 ${D}${datadir}/oqvr-games/proton.pin
}

PACKAGES = "${PN}-root ${PN}"
FILES:${PN} = "${bindir}/oqvr-games ${bindir}/oqvr-games-list ${systemd_system_unitdir} ${nonarch_base_libdir}/udev/rules.d /opt/oqvr-games"
FILES:${PN}-root = "${libexecdir}/oqvr-games ${datadir}/oqvr-games"
RDEPENDS:${PN} = "oqvr-lobby oqvr-netguard python3-core python3-io systemd"
RDEPENDS:${PN}-root = "bs-arm64 python3-core python3-json python3-netclient python3-compression python3-shell"
