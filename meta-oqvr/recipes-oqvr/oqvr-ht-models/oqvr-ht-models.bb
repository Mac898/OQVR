# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "oqvr-ht-models: the headset fetches the two models Monado's Mercury hand tracker loads"
DESCRIPTION = "No model file is part of this recipe or the image. oqvr-ht-models (userspace/hands) downloads \
grayscale_detection_160x160.onnx and grayscale_keypoint_jan18.onnx from Monado's hand-tracking-models repository when \
the user asks for it on the headset, checks them against the sha256 and size in ht-models.sha256 and keeps them in RAM \
(/run/oqvr-ht-models/models) for the session. The image's /usr/share/monado/hand-tracking-models is a link to that \
directory, one of the places Monado looks for the models, so nothing is written to the read-only root."
HOMEPAGE = "https://github.com/Mac898/OQVR"
LICENSE = "GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://oqvr-ht-models;beginline=2;endline=2;md5=eb6d9f9bdbcd341cc34277a457d9862d"

FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/hands:"
SRC_URI = "file://oqvr-ht-models file://ht-models.sha256"
S = "${UNPACKDIR}"

inherit allarch

do_configure[noexec] = "1"
do_compile[noexec] = "1"

OQVR_HT_MODELS_RUN = "/run/oqvr-ht-models/models"
do_install() {
	install -D -m 0755 ${S}/oqvr-ht-models ${D}${bindir}/oqvr-ht-models
	install -D -m 0644 ${S}/ht-models.sha256 ${D}${datadir}/oqvr/hands/ht-models.sha256
	# Dangling until a fetch: Monado skips a models folder that does not exist.
	install -d ${D}${datadir}/monado
	ln -s ${OQVR_HT_MODELS_RUN} ${D}${datadir}/monado/hand-tracking-models
}
FILES:${PN} = "${bindir}/oqvr-ht-models ${datadir}/oqvr/hands ${datadir}/monado"
# Python's sockets, TLS, hashes and HTTP client; the CA list for the repository's certificate.
RDEPENDS:${PN} = "python3-core python3-io python3-crypt python3-netclient python3-json ca-certificates"
