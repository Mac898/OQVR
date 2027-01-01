# SPDX-License-Identifier: GPL-3.0-or-later
SUMMARY = "OpenVR's hellovr_vulkan sample, a test client for SteamVR on the headset"
DESCRIPTION = "hellovr_vulkan from the OpenVR SDK release ${PV}, with the OpenVR API library of the same release \
linked in statically, and patches: -headless runs without a companion window (no window system, surface or \
swapchain; SIGINT and SIGTERM quit); a Vulkan 1.3 instance and every device feature up to 1.3, which the runtime's \
client library needs on the application's device; the first frame starts with no device poses; a fatal signal is reported \
on stderr with its file offsets and a backtrace; mapped memory is flushed before it is unmapped (a flush after the \
unmap crashes Turnip); -report SECONDS prints per window its frames, its waits and times, the compositor's counters for \
it, its frame timing and which of its frames were shown; -mark raw|standing draws one white bar that stays in the room, \
with the poses of that tracking space. It finds the SteamVR runtime through openvrpaths.vrpath like any \
OpenVR application. Installed in ${OQVR_HELLOVR_DIR}: bin/hellovr_vulkan, the sample's SPIR-V shaders and its texture. Also our \
bin/oqvr-frames (userspace/steamlink): the report of which frames of the running application SteamVR showed, built \
here with the same OpenVR API library; bin/oqvr-colours, known colours as an overlay; and bin/oqvr-nv12check \
(userspace/oqvr-vdec), which compares a decoded picture as the GPU reads it with the decoder's plain one."
HOMEPAGE = "https://github.com/ValveSoftware/openvr"
# The SDK and the sample are BSD-3-Clause; the sample's PNG decoder (lodepng) is Zlib; the API library's jsoncpp is
# public domain or MIT.
LICENSE = "BSD-3-Clause & Zlib & MIT & GPL-3.0-or-later"
LIC_FILES_CHKSUM = "file://LICENSE;md5=3f0ba432004f9cf11d8186503a8bd3d7 \
    file://samples/shared/lodepng.cpp;beginline=4;endline=23;md5=d0dc89acc7bf45c2e58212fbae4c0196 \
    file://src/jsoncpp.cpp;beginline=5;endline=68;md5=808d084058a6380fcf609c62e86bbfa5 \
    file://${UNPACKDIR}/oqvr-frames.cpp;beginline=1;endline=1;md5=c7b1c4aa6da6e09357a0c4ef85a8817e"

FILESEXTRAPATHS:prepend := "${OQVR_TOP}/userspace/steamlink:${OQVR_TOP}/userspace/oqvr-vdec:"

# The SDK release must not be newer than the SteamVR runtime (a runtime older than the client SDK refuses the
# application): 2.15.6 is the newest OpenVR release not newer than SteamVR 2.17.10.
SRC_URI = "https://github.com/ValveSoftware/openvr/archive/refs/tags/v${PV}.tar.gz;downloadfilename=openvr-${PV}.tar.gz \
    file://0001-hellovr_vulkan-headless-runs-without-a-companion-window.patch \
    file://0002-hellovr_vulkan-a-Vulkan-1.3-instance-and-the-device-features.patch \
    file://0003-hellovr_vulkan-start-with-no-device-poses.patch \
    file://0004-hellovr_vulkan-report-where-a-fatal-signal-hit.patch \
    file://0005-hellovr_vulkan-flush-mapped-memory-before-unmapping-it.patch \
    file://0006-hellovr_vulkan-a-frame-report-per-window.patch \
    file://0007-hellovr_vulkan-idle-stays-connected-and-draws-nothing.patch \
    file://0008-hellovr_vulkan-report-which-frames-the-display-showed.patch \
    file://0009-hellovr_vulkan-mark-draws-one-bar-that-stays-in-the-room.patch \
    file://oqvr-frames.cpp file://frame_count.hpp file://picture_turn.hpp file://oqvr-colours.cpp \
    file://oqvr-nv12check.c file://oqvr-nv12check.comp \
"
SRC_URI[sha256sum] = "e184cb625010fab7043a9d5e1e000fdeb3067a152bb3169ef53f64dfac37164c"
# A GitHub release archive, checked by sha256.
INSANE_SKIP += "src-uri-bad"
S = "${UNPACKDIR}/openvr-${PV}"

# Vulkan and SDL2 headers and libraries; X11 headers only for the sample's window code (SDL_syswm.h and the Xlib
# surface), which -headless never runs and which links no X11 library.
DEPENDS = "libsdl2 vulkan-loader vulkan-headers libx11 glslang-native"

OQVR_REV = "2"
inherit oqvr-program pkgconfig

OQVR_HELLOVR_DIR = "${OQVR_PROGRAMS_DIR}/hellovr"

# The OpenVR API library's sources and definitions as upstream's src/CMakeLists.txt builds them (static).
OQVR_OPENVR_API_SRC = "openvr_api_public.cpp jsoncpp.cpp vrcore/dirtools_public.cpp vrcore/envvartools_public.cpp \
    vrcore/pathtools_public.cpp vrcore/sharedlibtools_public.cpp vrcore/hmderrors_public.cpp \
    vrcore/vrpathregistry_public.cpp vrcore/strtools_public.cpp"
# Not samples/shared/strtools.cpp: the static API library already has those functions (vrcore/strtools_public.cpp;
# upstream's samples link the shared library, which keeps them inside), and linking both is a multiple definition.
OQVR_SAMPLE_SRC = "hellovr_vulkan/hellovr_vulkan_main.cpp shared/lodepng.cpp shared/Matrices.cpp \
    shared/pathtools.cpp"

do_configure[noexec] = "1"

do_compile() {
	rm -rf ${B}/obj
	install -d ${B}/obj
	for f in ${OQVR_OPENVR_API_SRC}; do
		${CXX} ${CXXFLAGS} -std=c++11 -fPIC -fvisibility=hidden -DVR_API_PUBLIC -DVRCORE_NO_PLATFORM \
			-DLINUX -DPOSIX -DLINUXARM64 -I${S}/src -I${S}/src/vrcore -I${S}/headers \
			-c ${S}/src/$f -o ${B}/obj/api-$(echo $f | tr / -).o
	done
	${AR} rcs ${B}/obj/libopenvr_api.a ${B}/obj/api-*.o
	# The sample as upstream's samples/CMakeLists.txt compiles it.
	objs=
	for f in ${OQVR_SAMPLE_SRC}; do
		o=${B}/obj/sample-$(echo $f | tr / -).o
		${CXX} ${CXXFLAGS} -std=c++11 -include ${S}/samples/shared/compat.h -DLINUX -DPOSIX -DGNUC \
			-I${S}/samples -I${S}/headers $(pkg-config --cflags sdl2 vulkan) -c ${S}/samples/$f -o $o
		objs="$objs $o"
	done
	${CXX} ${LDFLAGS} -o ${B}/hellovr_vulkan $objs ${B}/obj/libopenvr_api.a \
		$(pkg-config --libs sdl2 vulkan) -ldl -lpthread
	${CXX} ${CXXFLAGS} -ffile-prefix-map=${UNPACKDIR}=${TARGET_DBGSRC_DIR} -std=c++17 -Wall -Wextra -Werror -isystem ${S}/headers ${LDFLAGS} -o ${B}/oqvr-frames \
		${UNPACKDIR}/oqvr-frames.cpp ${B}/obj/libopenvr_api.a -ldl -lpthread
	${CXX} ${CXXFLAGS} -ffile-prefix-map=${UNPACKDIR}=${TARGET_DBGSRC_DIR} -std=c++17 -Wall -Wextra -Werror -isystem ${S}/headers ${LDFLAGS} -o ${B}/oqvr-colours \
		${UNPACKDIR}/oqvr-colours.cpp ${B}/obj/libopenvr_api.a -ldl -lpthread
	glslangValidator -V -x -o ${B}/obj/words ${UNPACKDIR}/oqvr-nv12check.comp
	{ echo '{'; cat ${B}/obj/words; echo '}'; } > ${B}/obj/oqvr-nv12check.spv.h
	${CC} ${CFLAGS} -ffile-prefix-map=${UNPACKDIR}=${TARGET_DBGSRC_DIR} -std=gnu11 -Wall -Wextra -Werror -I${B}/obj ${LDFLAGS} -o ${B}/oqvr-nv12check \
		${UNPACKDIR}/oqvr-nv12check.c $(pkg-config --cflags --libs vulkan)
}

do_install() {
	h=${D}${OQVR_HELLOVR_DIR}
	install -d $h/bin $h/shaders
	install -m 0755 ${B}/hellovr_vulkan $h/bin/hellovr_vulkan
	install -m 0755 ${B}/oqvr-frames ${B}/oqvr-colours ${B}/oqvr-nv12check $h/bin/
	# The sample loads ../shaders/<name>_{vs,ps}.spv and ../cube_texture.png relative to its own directory.
	for n in scene axes rendermodel companion; do
		for st in vs ps; do
			install -m 0644 ${S}/samples/bin/shaders/"$n"_$st.spv $h/shaders/
		done
	done
	install -m 0644 ${S}/samples/bin/cube_texture.png $h/cube_texture.png
	for n in $(${READELF} -d $h/bin/hellovr_vulkan | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
		case $n in
		libX* | libxcb* | libwayland* | libGL* | libEGL* | libopenvr_api*) bbfatal "hellovr_vulkan links $n" ;;
		esac
	done
}

FILES:${PN} = "${OQVR_HELLOVR_DIR}"
