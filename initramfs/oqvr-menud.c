// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * oqvr-menud: the in-headset menus' backend. One root process; the menus (the client's GUI, later a runtime
 * overlay) ask it for status and actions over a Unix stream socket, one verb per line. It never takes a path or a
 * command from a client: every verb maps to one fixed action below, every argument is checked against a fixed
 * shape, and programs run with a fixed argv (no shell) and a fixed environment.
 *
 *   oqvr-menud [--socket PATH] [--log PATH] [--bt] [--seconds N]
 *   oqvr-menud ask status | menu open | menu close | card | card put ID HEX
 *                                 asks the running one and prints its answer
 *   oqvr-menud --selftest
 *
 * Protocol: a request is one line of printable ASCII words separated by single spaces (at most 1023 bytes). The
 * answer is zero or more data lines, then one line "ok [TEXT]" or "err TEXT". Only clients of this program's own
 * user (root on the headset) are served (SO_PEERCRED).
 *
 *   ping                          ok oqvr-menud 1
 *   help                          the verb list
 *   status                        monitor STATE-LINE | client LINE | vol LINE | sound LINE (as sound) | volume LINE |
 *                                 bt mode MODE | steamlink ready|running (none: no such line) |
 *                                 pc address HOST|- yes|no (as pc) | stream waiting|video HOST (Steam Link's stream,
 *                                 while there is one) | rate N | version V | clock HH:MM (only while it is known) |
 *                                 programs ready (only while WayVR runs) |
 *                                 wifi KEY=VALUE... | update LINE (as update) | packages STATE... (oqvr-packages'
 *                                 update; none without one), then ok. volume:
 *                                 the read-write volume as the kernel's userdata handoff reports it and whether it is
 *                                 mounted, or "none (...)"; bt mode: off, starting, full (up: the actions work),
 *                                 stopping, or query-only (hci_uart's query_only: the chip's version read, then
 *                                 powered off); reads only
 *   warn                          the monitor's state line (/tmp/oqvr/monitor/state), or "monitor none"
 *   watch                         ok, then "state LINE" whenever the monitor's state line changes (checked each
 *                                 second) and "menu open|closed" whenever the system menu opens or closes; the
 *                                 current ones at once
 *   menu                          menu open|closed: the system menu's state as last set here
 *   menu open|close|toggle        set it; a change goes to every watcher. The runtime (the Meta button) and the
 *                                 menu itself (its own close) set it; the runtime watches, so an application loses
 *                                 its focus while the menu is open and gets it back when the menu closes
 *   vol get|up|down [OUT]         oqvr-vol of the client bundle, as is (its ceilings and floor are the only ones)
 *   vol set DB [OUT]              DB 0 or negative, in steps of 0.75 (-14.25), OUT headphone|speaker
 *   sound                         sound out OUT mic MIC: the user's sound settings (/tmp/oqvr/user audio and mic,
 *                                 each file's first word; missing or another word: the lobby's defaults, speaker
 *                                 and on); reads only
 *   sound out speaker|headphone|bluetooth|off   (bluetooth: Bluetooth headphones while connected, else the speaker)
 *   sound mic on|off              the user's audio or mic setting, written in RAM (/tmp/oqvr/user, which the lobby
 *                                 reads at its start): it takes effect at the next start of the lobby, whose start
 *                                 script sets the mixer for it as for the app's own settings. Nothing here touches
 *                                 the mixer
 *   app list                      the fixed app table: lobby, and steamlink and programs where they can run
 *   app launch lobby              oqvr-client start with the lobby's fixed command; while SteamVR's service has the
 *                                 display, the unit that ends it and brings the lobby back (oqvr-lobby-back.service)
 *   app launch steamlink          Steam Link with the user's PC address (oqvr-steamlink.service), if `oqvr-steamvr
 *                                 stream check` says it could start, else its reason. Neither is waited for; both
 *                                 close the system menu, whose runtime ends
 *   app launch programs           WayVR opened on its list of programs (oqvr-wayvr-show.service, which sends WayVR two
 *                                 fixed messages as WayVR's own user), only while WayVR runs; closes the system menu
 *   app stop                      oqvr-client stop --no-wait menu (requests are answered one at a time: the
 *                                 client's end is not waited for here; app status shows it)
 *   app status                    oqvr-client status
 *   update                        update LINE: the release check's last state line (oqvr-update-check), or "update
 *                                 none"; a request or a check with no answer in time reads as "failed ...
 *                                 why=no-answer"; reads only
 *   update check                  a release check request (/tmp/oqvr/update-request; its path unit starts the check
 *                                 as an unprivileged user), only if the check is installed; and the package feed asked
 *                                 (oqvr-packages update check, in its unit). Nothing here touches the network
 *   update list                   what oqvr-packages last found there: "stream release|testing", "last ok|reverted" (how
 *                                 the last update ended), "pkg NAME OLD NEW BYTES MORE", "held NAME OLD NEW", "back NAME
 *                                 OLD NEW BYTES"; reads only
 *   update changes NAME           "change VERSION TEXT", the news of one of these packages; reads only
 *   update all|back|get NAME      oqvr-packages update, in its unit: every newer package, those from the test stream
 *                                 back to the release's, or one. It asks for itself whether it may; status has its state
 *   update stream release|testing where updates come from (oqvr-packages stream), then update check
 *   pc                            pc address HOST|- yes|no: the user's PC, and whether Steam Link can use it (an IPv4
 *                                 address on a private network); reads only
 *   pc set ADDRESS                the user's PC from now on, an IPv4 address on a private network (is_pc): the user's
 *                                 setting (/tmp/oqvr/user/pc_address, its port kept), and with the app's mark of its
 *                                 own last change (pc_set) also in /var/lib/oqvr, for the next start of Linux, and in
 *                                 RAM for the app after the return. Nothing is sent to the address from here
 *   pc find                       PCs that announce a WiVRn server on this network: "found ADDRESS NAME" each, from
 *                                 one run of oqvr-find-pcs.service (an unprivileged program that sends one question to
 *                                 the network). A PC with only SteamVR on it announces nothing
 *   rate 72|90|120                the rate of applications from the next start of the lobby or Steam Link, as the
 *                                 user's setting (display_rate), kept in /var/lib/oqvr. The display stays at 120 Hz
 *   report                        oqvr-report into /var/lib/oqvr/reports, where one is kept: "ok PATH". The one before
 *                                 goes only when the new one is whole; "err" (a full storage is said) leaves it
 *   sleep                         a sleep request to the power key's sleep daemon (its state dir: request), only
 *                                 while it runs and reports awake; the daemon runs its own sleep hook. The system
 *                                 menu closes with it (pushed to watchers), so the headset does not wake with the
 *                                 application paused behind a menu nobody opened
 *   return                        the init's return request (/tmp/oqvr/boot-return), as the power key's 3-6 s hold
 *   return android                on a start without the app: Android at power-on from now on (oqvr-choice), then the
 *                                 same request; refused where that cannot be set (status: android no)
 *   lock                          lock on|off: the lock of a start without the app (oqvr-state). While it is on, only
 *                                 ping, warn, watch, lock, sleep, return and a short status are answered
 *   lock now                      locks
 *   lock after SECONDS            how long off the head until it locks (60 to 86400); kept with the settings
 *   lock pin OLD NEW              another PIN (oqvr-state pin): "ok", or "err" with the reason. Up to a minute
 *   lock try PIN                  "ok" and open, or "err left N"; at 0 the headset restarts
 *                                 While it is locked the sound and the microphone are off (oqvr-vol mute), also what a
 *                                 stream switches on meanwhile
 *   card                          a tester's question, shown in the headset: "card none", or "card ID STATE AGE", AGE in
 *                                 seconds since that state: waiting, shown, or the answer (ok, problem, repeat, stop)
 *   card put ID HEX               a new one, in place of the one before: 1 to 300 characters of printable ASCII, in
 *                                 hex. Not while the headset sleeps. Watchers get "card ID HEX" while it is to be
 *                                 seen (not asleep, not locked) and "card none" after that. It is text on a screen
 *                                 and an answer to read: nothing here acts on either
 *   card shown ID                 the runtime's: it is in front of the wearer
 *   card answer ID WORD           the runtime's: the button that was pressed
 *                                 Every card verb is refused unless the launch set question_cards (/tmp/oqvr/user) to on:
 *                                 a test launch from a PC does, the app has no such setting
 *   usb on|off                    the USB interfaces for the PC (oqvr-usb.service) for this start: nothing of them runs
 *                                 until then. The status has usb on|off where it can work: the user's folder is on the
 *                                 volume, or this is a start without the app
 * On a start without the app (/run/oqvr-state/ended, which the bring-up makes) the status also has: lock on|off |
 * android yes|no (whether `return android` can work) | ended WHY (how the last start ended); a watcher also gets "lock
 * on|off" at once and at each change.
 *   wifi status|list|saved|scan|forget ID
 *   wifi connect SSIDHEX [PASSHEX | peap|ttls USERHEX PASSHEX SERVER]
 *                                 oqvr-wifi's verb of that name (its header says what each does and answers), run in a
 *                                 child that answers the client itself; a connect takes up to 55 s. One of connect and
 *                                 forget at a time
 *   bt on|off                     oqvr-bt.service restarted or stopped without waiting for it (status shows bt
 *                                 mode), and that remembered (oqvr-bt set) for the next launch too, with the user's
 *                                 bluetooth setting of this boot set to `last` (/tmp/oqvr/user). Off stops it first; an
 *                                 "err" then says that only the remembering failed                       (--bt only)
 *   bt list                       the devices bluetoothd knows (bluetoothctl devices Connected, devices Paired,
 *                                 devices): "dev ADDR connected|paired|seen NAME", in that order, the seen ones with a
 *                                 name of their own first, then by the last scan's signal, strongest first; "more N"
 *                                 for N seen ones beyond BT_DEVS_MAX; full mode only; reads only
 *   bt scan                       discovery for BT_SCAN_S seconds (bluetoothctl --timeout N scan on), near its end
 *                                 each seen device's signal (bluetoothctl info ADDR)                 (--bt only)
 *   bt pair ADDR                  bluetoothctl pairable on (without it the device keeps no key, and bluetoothd refuses
 *                                 its input), --agent NoInputNoOutput pair ADDR, pairable off whatever came of it;
 *                                 ok only if `info ADDR` then says Bonded: yes; trust ADDR, one try of connect ADDR
 *                                 in the time left (ok whether it connects or not); "ok audio" if the device plays
 *                                 sound (from info ADDR). A keyboard (by info's Icon) pairs with --agent DisplayOnly:
 *                                 status then has "bt code DIGITS", which the user types on it          (--bt only)
 *   bt connect|disconnect ADDR    bluetoothctl connect|disconnect ADDR; connect's ok as pair's          (--bt only)
 *   bt forget ADDR                bluetoothctl remove ADDR                                             (--bt only)
 *
 * While NetworkManager has wlan0 (the bring-up's mark, NM_MARK) every wifi verb is oqvr-wifi's. Without it the bring-up
 * runs wpa_supplicant itself with the app's one network: status, list and saved are then read from wpa_supplicant, forget
 * takes a network out of its memory until the next start, and scan and connect are refused.
 *
 * Bluetooth: the actions (scan, pair, connect, disconnect, forget) are off unless --bt is given, and need full mode.
 * They run the image's bluetoothctl (BlueZ's command line client of bluetoothd) in the image's root with a fixed
 * argv; the address is checked as AA:BB:CC:DD:EE:FF first. Forget removes the device and its keys from bluetoothd,
 * which keeps them on the read-write volume if there is one, else in RAM.
 * Pairing: most devices need no code. A keyboard gets one to type, shown by the menu from the status line "bt code"
 * while the pairing waits for it; it is in memory only, and never logged. Nothing can be typed here, so a device that
 * wants a PIN from the headset (from before Bluetooth 2.1) can not pair.
 * An action that fails is answered with the reason in words (bt_why). While Bluetooth is off because it failed, the
 * status has a line "bt why TEXT" after "bt mode off": the bring-up's own reason.
 *
 * The lock's PINs go to oqvr-state in the same way.
 * A Wi-Fi password is only ever in the request line and in the pipe to oqvr-wifi, never in an argument or a log; the line
 * is wiped after use. A connect is logged without the network's name.
 *
 * Files (under OQVR_TEST_ROOT in test mode: a directory holding the file OQVR_TEST_ROOT):
 *   /tmp/oqvr/menu/sock                 the socket (directory 0700, socket 0600)
 *   /tmp/oqvr/monitor/state             read: the init's monitor's state line
 *   /tmp/oqvr/sleep/state, request      read: the sleep daemon's state; written: the sleep request
 *   /tmp/oqvr/boot-return               written: the return request
 *   /tmp/oqvr/user/audio, mic, bluetooth   read and written (a new file renamed over the old one, 0600; never the
 *                                       directory, which the bring-up made)
 *   /tmp/oqvr/user/pc_address, display_rate   the same
 *   /tmp/oqvr/user/question_cards       read: whether there are question cards
 *   /tmp/oqvr/user/pc_set               read: the app's mark of its last change of the PC
 *   /tmp/oqvr/user/utc_offset           read: the time zone as the app wrote it at the launch (zone_offset)
 *   /tmp/oqvr/pc-address                written: the PC set here, for the return's record
 *   /var/lib/oqvr/pc-address, display-rate, reports   written: on the read-write volume when there is one
 *   /run/oqvr-steamvr.stream            read: whether Steam Link's stream waits for video
 *   /run/oqvr-find-pcs/list             read: what the last search found (another user's file, as the state above)
 *   /run/systemd/timesync/synchronized  looked for: the clock is right
 *   /usr/share/oqvr-update/version      read
 *   /usr/bin/oqvr-report                run
 *   /run/oqvr-update/state              read: the release check's state line (a regular file only, never followed
 *                                       as a link, without blocking: the check's unprivileged user owns it)
 *   /tmp/oqvr/update-request            written: the release check request; its time read
 *   /usr/bin/oqvr-update-check          looked for (not run here)
 *   /run/oqvr-packages/update, update.list, update.last, store/.oqvr/stream   read: the package feed's answers
 *   /usr/bin/oqvr-packages              run (stream)
 *   /sys/kernel/quest2_handoff/status   read: its volume line
 *   /proc/self/mounts                   read: where the volume's device is mounted
 *   /usr/bin/oqvr-client                run
 *   /usr/bin/oqvr-steamvr               run (stream check)
 *   /tmp/oqvr/addon                     looked for: the launch carried a SteamVR image
 *   /tmp/oqvr/client/cmd                read: whether SteamVR's service is the client
 *   /run/oqvr-steamvr.stay              removed when the user asks for the lobby
 *   /opt/oqvr/wv/bin/oqvr-vol           run
 *   /proc/bus/input/devices, /dev/input/eventN   read: the volume keys (KEY_DEVS)
 *   /opt/oqvr/lobby                     the lobby's start command (given to oqvr-client)
 *   /sys/module/hci_uart/parameters/query_only, /sys/class/bluetooth/hci0, /run/oqvr-bt/up   read: the Bluetooth
 *                                       mode
 *   /run/oqvr-bt/keys                   read: whether pairings are kept on the volume ("bt keys" in the status)
 *   /tmp/oqvr/boot-bringup/bt.status, bt.why   read: why Bluetooth is off (bt.why: its start ended before the driver
 *                                       was loaded)
 *   /run/wpa_supplicant/wlan0           wpa_supplicant's control socket
 *   /run/oqvr-wifi/nm                   looked for: NetworkManager has wlan0
 *   /usr/bin/oqvr-wifi, /usr/bin/bluetoothctl, /usr/local/sbin/oqvr-bt, /usr/bin/systemctl run
 * Programs run with PATH=/usr/sbin:/usr/bin:/sbin:/bin, at most RUN_MAX_S seconds (oqvr-wifi ends by itself within 57 s; the
 * Bluetooth actions BT_MAX_S for all their steps together, a report REPORT_MAX_S), then SIGTERM to their process group and SIGKILL 2 s
 * later; at most OUT_MAX bytes of their output are kept (a device list BT_OUT_MAX). Requests are answered one at a
 * time, but for the bt and wifi verbs, pc find and report: each runs in a child of this program, which answers it, while the others go on. One
 * connection's requests stay in order. One of scan, pair, connect, disconnect and forget runs at a time; another one
 * meanwhile is answered "err busy"; so with pc find and report.
 *
 * A stream of Steam Link that waits for video longer than STREAM_WAIT_S opens the system menu once, on the page that
 * says what to check: without video there is nothing else to see.
 *
 * The headset's volume keys: `oqvr-vol up` or `down` for each press, again every KEY_EVERY_MS while one is held, until the
 * level no longer changes. Asleep or locked they do nothing. The power key is oqvr-sleepd's.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/vfs.h>
#include <linux/magic.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SOCK_PATH "/tmp/oqvr/menu/sock"
#define STATE_FILE "/tmp/oqvr/monitor/state"
#define SLEEP_DIR "/tmp/oqvr/sleep"
#define RETURN_FILE "/tmp/oqvr/boot-return"
#define USER_DIR "/tmp/oqvr/user"
#define HANDOFF_STATUS "/sys/kernel/quest2_handoff/status"
#define MOUNTS "/proc/self/mounts"
#define VOL_DEV "/dev/mapper/qkx-vol"
#define CLIENT_BIN "/usr/bin/oqvr-client"
#define WIFI_BIN "/usr/bin/oqvr-wifi"
#define NM_MARK "/run/oqvr-wifi/nm"
#define BTCTL_BIN "/usr/bin/bluetoothctl"
#define OQVR_BT_BIN "/usr/local/sbin/oqvr-bt"
#define SYSTEMCTL_BIN "/usr/bin/systemctl"
#define BT_UNIT "oqvr-bt.service"
#define VOL_BIN "/opt/oqvr/wv/bin/oqvr-vol"
#define INPUT_LIST "/proc/bus/input/devices"
#define INPUT_DIR "/dev/input"
#define LOBBY_CMD "/opt/oqvr/lobby"
#define STEAMVR_BIN "/usr/bin/oqvr-steamvr"
#define STEAMVR_ADDON "/tmp/oqvr/addon"
#define STEAMVR_STAY "/run/oqvr-steamvr.stay"
#define STEAMVR_SERVICE "oqvr-steamvr service"
#define CLIENT_CMD "/tmp/oqvr/client/cmd"
#define LOBBY_BACK_UNIT "oqvr-lobby-back.service"
#define STEAMLINK_UNIT "oqvr-steamlink.service"
#define WAYVR_CGROUP "/sys/fs/cgroup/oqvr.slice/oqvr-apps.slice/oqvr-wayvr.service/cgroup.events"
#define PROGRAMS_UNIT "oqvr-wayvr-show.service"
#define WPA_CTRL "/run/wpa_supplicant/wlan0"
#define BT_QUERY_ONLY "/sys/module/hci_uart/parameters/query_only"
#define BT_HCI "/sys/class/bluetooth/hci0"
#define BT_UP "/run/oqvr-bt/up"
#define BT_KEYS "/run/oqvr-bt/keys" /* where the pairings are: volume, ram or ram-unwritable */
#define BT_STATUS "/tmp/oqvr/boot-bringup/bt.status"
#define BT_WHY "/tmp/oqvr/boot-bringup/bt.why" /* a start that ended before the driver was loaded */
#define UPDATE_STATE "/run/oqvr-update/state"
#define UPDATE_REQUEST "/tmp/oqvr/update-request"
#define UPDATE_BIN "/usr/bin/oqvr-update-check"
#define PACKAGES_BIN "/usr/bin/oqvr-packages"
#define PACKAGES_STATE "/run/oqvr-packages/update"
#define PACKAGES_LIST "/run/oqvr-packages/update.list"
#define PACKAGES_LAST "/run/oqvr-packages/update.last"
#define PACKAGES_STREAM "/run/oqvr-packages/store/.oqvr/stream"
#define PACKAGES_UNIT "oqvr-packages-update@%s.service"
#define PC_LIVE "/tmp/oqvr/pc-address"
#define STORE_DIR "/var/lib/oqvr"
#define REPORT_DIR "/var/lib/oqvr/reports"
#define REPORT_NEW REPORT_DIR "/.new" /* one being made */
#define REPORT_BIN "/usr/bin/oqvr-report"
#define STREAM_STATE "/run/oqvr-steamvr.stream"
#define FIND_UNIT "oqvr-find-pcs.service"
#define FIND_LIST "/run/oqvr-find-pcs/list"
#define SYNCED "/run/systemd/timesync/synchronized"
#define CLOCK_FLOOR 1798070400 /* 2026-12-24: timesyncd says SYNCED too when the kernel refused the new time */
#define VERSION_FILE "/usr/share/oqvr-update/version"
#define STATE_BIN "/usr/local/sbin/oqvr-state"
#define LOCK_FILE "/run/oqvr-state/locked"
#define LOCK_PIN "/run/oqvr-state/pin" /* there is a PIN on this start */
#define LOCK_AFTER "300" /* oqvr-state's own */
#define MUTE_EVERY_S 5
#define UNMUTE_EVERY_S 15 /* headphones that were not there at the PIN */
#define ASLEEP "/tmp/oqvr/sleep/asleep"
#define ENDED_FILE "/run/oqvr-state/ended"
#define SLEEP_BIN "/usr/bin/oqvr-sleep"
#define USB_BIN "/usr/libexec/oqvr-usb/oqvr-usb-switch"
#define USB_HOME "/home" /* the shared folder's; in RAM without the volume, where nothing is shared */
#define USB_UNIT "oqvr-usb.service"
#define USB_DIR "/run/oqvr-usb" /* there while the unit runs: its program ends by itself without the cable, at the lock, after an hour */
#define CHOICE_BIN "/usr/local/sbin/oqvr-choice"
#define MISC "/dev/disk/by-partlabel/misc"
#define CARDS_ON USER_DIR "/question_cards"
#define CARD_TEXT_MAX 300
#define UPDATE_WAIT_S 35 /* the check's unit allows 30 s, then 2 s to stop */

#define LINE_MAX_B 1024
#define CLIENTS_MAX 8
#define OUT_MAX 4096
#define RUN_MAX_S 10
#define REPORT_MAX_S 50 /* below the panel's wait of 60 s, with the 2 s to end */
#define KEY_HOLD_MS 500 /* a volume key held this long repeats */
#define KEY_EVERY_MS 300
#define STREAM_WAIT_S 5 /* a PC that is ready sends video sooner */
#define FOUND_MAX 6
#define WPA_WAIT_MS 5000
#define LOG_MAX 262144
/* The panel waits 60 s for an action's answer: each, with the 2 s its programs may take to end, stays below that. */
#define BT_MAX_S 20
#define BT_PAIR_S 14
#define BT_KEYS_S 35 /* a keyboard: the user reads the code and types it; Bluetooth itself waits 30 s */
#define BT_LIST_S 4
#define BT_STEP_S 2 /* one question or switch around a pairing */
#define BT_SCAN_S 8
#define BT_AUDIO_SINK "(0000110b-" /* the service of whatever plays A2DP sound */
#define BT_INFO_S 3 /* the last seconds of a scan: each device's signal asked for */
#define BT_DEVS_MAX 48
#define BT_OUT_MAX 32768

static char *ENV[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin", "HOME=/root", NULL, NULL };

struct client {
	int fd;
	int watch;
	pid_t child;            /* answers this client's request; nothing more is read from it until it ends */
	size_t len;
	char buf[LINE_MAX_B];
};

/* What a Bluetooth child tells the daemon and the others: the signal of the devices the last scan saw, in dBm */
struct signals {
	int n;
	struct {
		char addr[18];
		int dbm;
	} dev[BT_DEVS_MAX];
	char code[7]; /* what to type on the keyboard being paired, "" if nothing */
};

/* The volume keys' devices: down is on the power key's chip, up on a GPIO */
static const char *const KEY_DEVS[] = { "pm8941_resin", "gpio-keys" };
#define KEY_DEVS_N ((int)(sizeof(KEY_DEVS) / sizeof(KEY_DEVS[0])))

static struct {
	char root[256];
	char sock[512];
	const char *log_path;
	int log_fd;
	int lfd;
	int bt;
	long seconds;
	struct client cl[CLIENTS_MAX];
	pid_t bt_child;          /* the child that runs a Bluetooth action (0: none) */
	pid_t job_child;         /* the same for a report or a search */
	time_t waiting_since;    /* Steam Link's stream has waited for video since then (0: it does not) */
	int waiting_told;        /* the menu was opened for it */
	pid_t wifi_child;        /* the child that joins or forgets a network (0: none) */
	struct signals *sig;     /* shared with the children: a scan writes it, a list reads it */
	char state[512];         /* the last monitor state line sent to watchers */
	int menu_open;           /* the system menu's state (the menu verb) */
	int locked;              /* the lock as last told to watchers */
	int muted;               /* the lock's silence is on, or was not undone */
	long muted_at;
	int mute_bad;            /* said once */
	int key_fd[KEY_DEVS_N];  /* the volume keys, -1: not there */
	int key_steps;           /* presses not acted on yet: up counts 1, down -1 */
	int key_held;            /* the key held down: 1, -1 or 0 */
	long key_next;           /* ms: when it repeats */
	char key_said[256];      /* oqvr-vol's answer to the last step */
	unsigned long card_id;   /* the question (0: none), its text in hex, what became of it and when */
	char card_hex[2 * CARD_TEXT_MAX + 1];
	const char *card_state;
	time_t card_at;
	int card_out;            /* the watchers have it as one to show */
	char test_env[300];
} g = { .log_fd = 2, .muted = 1 };

static volatile sig_atomic_t g_stop;

static void on_signal(int sig) { (void)sig; g_stop = 1; }
static void on_child(int sig) { (void)sig; } /* ends the wait in poll() */

static void wipe(void *p, size_t n) { explicit_bzero(p, n); }

static void say(const char *fmt, ...)
{
	char b[600];
	struct timespec ts;
	va_list ap;
	int n;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	n = snprintf(b, sizeof(b), "oqvr-menud: [%ld] ", (long)ts.tv_sec);
	va_start(ap, fmt);
	vsnprintf(b + n, sizeof(b) - (size_t)n - 1, fmt, ap);
	va_end(ap);
	n = (int)strlen(b);
	b[n++] = '\n';
	if (g.log_path) {
		struct stat st;
		if (fstat(g.log_fd, &st) == 0 && st.st_size > LOG_MAX) {
			char old[520];
			snprintf(old, sizeof(old), "%s.1", g.log_path);
			rename(g.log_path, old);
			int fd = open(g.log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
			if (fd >= 0) {
				close(g.log_fd);
				g.log_fd = fd;
			}
		}
	}
	if (write(g.log_fd, b, (size_t)n) < 0) {
		/* nothing to do: the log is best effort */
	}
}

static void path(char *out, size_t n, const char *p) { snprintf(out, n, "%s%s", g.root, p); }

/* --- argument shapes ------------------------------------------------------------------------------------ */

/* A dB level as oqvr-vol takes it: 0 or -0..-99 with .25, .5, .75 or nothing (oqvr-vol checks its steps and clamps). */
static int is_db(const char *s)
{
	if (!strcmp(s, "0") || !strcmp(s, "-0"))
		return s[0] == '0';
	if (*s++ != '-' || *s < '0' || *s > '9')
		return 0;
	if (*s++ != '0' && *s >= '0' && *s <= '9')
		s++;
	return !*s || !strcmp(s, ".25") || !strcmp(s, ".5") || !strcmp(s, ".75");
}

/* A PC's IPv4 address as Steam Link takes it (oqvr-steamvr, link_pc): on a private network, not on the USB link
 * (10.42.0.0/24), not a network's own or broadcast address. */
static int is_pc(const char *s)
{
	int q[4], n;
	for (n = 0; n < 4; n++) {
		int v = 0, d = 0;
		for (; *s >= '0' && *s <= '9' && d < 3; d++)
			v = v * 10 + (*s++ - '0');
		if (!d || v > 255 || (d > 1 && s[-d] == '0') || *s != (n < 3 ? '.' : 0))
			return 0;
		q[n] = v;
		s += n < 3;
	}
	if (q[3] == 0 || q[3] == 255 || (q[0] == 10 && q[1] == 42 && q[2] == 0))
		return 0;
	return q[0] == 10 || (q[0] == 172 && q[1] >= 16 && q[1] <= 31) || (q[0] == 192 && q[1] == 168);
}

static int is_uint(const char *s, int max_digits)
{
	int i;
	for (i = 0; s[i]; i++)
		if (s[i] < '0' || s[i] > '9' || i >= max_digits)
			return 0;
	return i > 0;
}

static int hexval(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

/* --- output to a client ------------------------------------------------------------------------------------- */

static void send_raw(struct client *c, const char *s, size_t n)
{
	while (n && c->fd >= 0) {
		ssize_t w = send(c->fd, s, n, MSG_NOSIGNAL);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0) {
			close(c->fd);
			c->fd = -1;
			return;
		}
		s += w;
		n -= (size_t)w;
	}
}

/* One line; control characters become '?'. */
static int reply(struct client *c, const char *fmt, ...)
{
	char b[1200];
	va_list ap;
	size_t i, n;

	va_start(ap, fmt);
	vsnprintf(b, sizeof(b) - 1, fmt, ap);
	va_end(ap);
	n = strlen(b);
	for (i = 0; i < n; i++)
		if ((unsigned char)b[i] < 0x20 || b[i] == 0x7f)
			b[i] = '?';
	b[n++] = '\n';
	send_raw(c, b, n);
	return 0;
}

/* Each line of text as "PREFIX line". */
static void reply_lines(struct client *c, const char *prefix, char *text)
{
	char *save = NULL, *l;
	for (l = strtok_r(text, "\n", &save); l; l = strtok_r(NULL, "\n", &save))
		reply(c, "%s %s", prefix, l);
}

/* --- programs ---------------------------------------------------------------------------------------------- */

/* Run argv[0] (a path under the root) with argv, a fixed environment and no stdin; its output (stdout and
 * stderr, at most outsz - 1 bytes) in out, given to seen (if there is one) whenever there is more of it. The exit
 * status, or -1 if it did not run or ran too long. */
static int run_seen(char *const argv[], char *out, size_t outsz, int max_s, void (*seen)(const char *out))
{
	int p[2];
	pid_t pid;
	size_t got = 0;
	struct timespec t0, now;
	int status = 0, termed = 0;

	out[0] = 0;
	if (pipe2(p, O_CLOEXEC) < 0)
		return -1;
	pid = fork();
	if (pid < 0) {
		close(p[0]);
		close(p[1]);
		return -1;
	}
	if (pid == 0) {
		int nul = open("/dev/null", O_RDONLY);
		setsid();
		signal(SIGPIPE, SIG_DFL);
		if (nul >= 0)
			dup2(nul, 0);
		dup2(p[1], 1);
		dup2(p[1], 2);
		execve(argv[0], argv, ENV);
		_exit(127);
	}
	close(p[1]);
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (;;) {
		struct pollfd pf = { .fd = p[0], .events = POLLIN };
		clock_gettime(CLOCK_MONOTONIC, &now);
		long el = (now.tv_sec - t0.tv_sec) * 1000 + (now.tv_nsec - t0.tv_nsec) / 1000000;
		if (el >= max_s * 1000L) {
			if (termed == 0) {
				kill(-pid, SIGTERM);
				termed = 1;
				max_s += 2;
				continue;
			}
			kill(-pid, SIGKILL);
			termed = 2;
			break;
		}
		int r = poll(&pf, 1, 200);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			continue;
		char b[512];
		ssize_t n = read(p[0], b, sizeof(b));
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		if (got < outsz - 1) {
			size_t k = (size_t)n < outsz - 1 - got ? (size_t)n : outsz - 1 - got;
			memcpy(out + got, b, k);
			got += k;
			out[got] = 0;
			if (seen)
				seen(out);
		}
	}
	close(p[0]);
	out[got] = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	if (termed) {
		say("%s ran over %d s: stopped", argv[0], max_s);
		return -1;
	}
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static int run(char *const argv[], char *out, size_t outsz, int max_s)
{
	return run_seen(argv, out, outsz, max_s, NULL);
}

/* --- wpa_supplicant's control socket ------------------------------------------------------------------------- */

/* Send cmd, the answer (at most n - 1 bytes) in ans. 0 done, -1 not reachable or no answer in WPA_WAIT_MS. */
static int wpa(const char *cmd, char *ans, size_t n)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	sa_family_t af = AF_UNIX;
	char p[512];
	int fd, rc = -1;

	ans[0] = 0;
	path(p, sizeof(p), WPA_CTRL);
	if (strlen(p) >= sizeof(a.sun_path))
		return -1;
	strcpy(a.sun_path, p);
	fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	/* autobind: an abstract address of our own, where the answer comes back */
	if (bind(fd, (struct sockaddr *)&af, sizeof(af)) < 0 || connect(fd, (struct sockaddr *)&a, sizeof(a)) < 0 ||
	    send(fd, cmd, strlen(cmd), 0) < 0)
		goto out;
	for (;;) {
		struct pollfd pf = { .fd = fd, .events = POLLIN };
		int r = poll(&pf, 1, WPA_WAIT_MS);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			goto out;
		ssize_t k = recv(fd, ans, n - 1, 0);
		if (k < 0)
			goto out;
		ans[k] = 0;
		if (ans[0] == '<')          /* an event (we never attach; skipped anyway) */
			continue;
		rc = 0;
		break;
	}
out:
	close(fd);
	return rc;
}

static int wpa_ok(const char *cmd)
{
	char a[64];
	return wpa(cmd, a, sizeof(a)) == 0 && !strncmp(a, "OK", 2) ? 0 : -1;
}

/* wpa_supplicant's escaped SSID text (printf_encode) back to bytes, as hex in out. */
static void ssid_text_to_hex(const char *s, char *out, size_t n)
{
	size_t o = 0;
	while (*s && o + 3 <= n) {
		unsigned char c = (unsigned char)*s++;
		if (c == '\\' && *s) {
			char e = *s++;
			switch (e) {
			case 'n': c = '\n'; break;
			case 'r': c = '\r'; break;
			case 't': c = '\t'; break;
			case 'e': c = 27; break;
			case 'x':
				if (hexval(s[0]) >= 0 && hexval(s[1]) >= 0) {
					c = (unsigned char)(hexval(s[0]) * 16 + hexval(s[1]));
					s += 2;
				} else {
					c = 'x';
				}
				break;
			default: c = (unsigned char)e; break;
			}
		}
		snprintf(out + o, 3, "%02x", c);
		o += 2;
	}
	out[o] = 0;
}

/* One LIST_NETWORKS line "ID\tSSID\tBSSID\tFLAGS" (the SSID escaped as in SCAN_RESULTS), cut up in place: the id,
 * the SSID's bytes as hex in hex, the flags ("-" if none) in *flags. -1 for the header or a line of another shape. */
static int saved_line(char *l, char *hex, size_t n, const char **flags)
{
	char *f[4], *s = l;
	int k = 0;
	while (k < 4 && s) {
		f[k++] = s;
		s = k < 4 ? strchr(s, '\t') : NULL;
		if (s)
			*s++ = 0;
	}
	if (k < 3 || !is_uint(f[0], 6))
		return -1;
	ssid_text_to_hex(f[1], hex, n);
	*flags = k == 4 && f[3][0] ? f[3] : "-";
	return atoi(f[0]);
}

/* 1 if wpa_supplicant has network ID, 0 if not, -1 if it is not reachable */
static int network_saved(int id)
{
	char a[8192], hex[80], *save = NULL, *l;
	const char *flags;
	if (wpa("LIST_NETWORKS", a, sizeof(a)) < 0)
		return -1;
	for (l = strtok_r(a, "\n", &save); l; l = strtok_r(NULL, "\n", &save))
		if (saved_line(l, hex, sizeof(hex), &flags) == id)
			return 1;
	return 0;
}

/* --- verbs -------------------------------------------------------------------------------------------------- */

static int read_line(const char *rel, char *out, size_t n)
{
	char p[512];
	FILE *f;
	path(p, sizeof(p), rel);
	out[0] = 0;
	f = fopen(p, "re");
	if (!f)
		return -1;
	if (!fgets(out, (int)n, f))
		out[0] = 0;
	fclose(f);
	out[strcspn(out, "\n")] = 0;
	return out[0] ? 0 : -1;
}

/* A file another user owns: a regular file only (no link followed, no FIFO waited on), at most n - 1 bytes,
 * anything but printable ASCII and line ends as '?'. */
static int read_foreign(const char *rel, char *out, size_t n)
{
	char p[512];
	struct stat st;
	ssize_t r;
	int fd;
	path(p, sizeof(p), rel);
	out[0] = 0;
	fd = open(p, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return -1;
	if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		return -1;
	}
	r = read(fd, out, n - 1);
	close(fd);
	if (r <= 0)
		return -1;
	out[r] = 0;
	for (char *q = out; *q; q++)
		if (*q != '\n' && ((unsigned char)*q < 0x20 || (unsigned char)*q > 0x7e))
			*q = '?';
	return out[0] ? 0 : -1;
}

/* Its first line */
static int read_foreign_line(const char *rel, char *out, size_t n)
{
	if (read_foreign(rel, out, n) < 0)
		return -1;
	out[strcspn(out, "\n")] = 0;
	return out[0] ? 0 : -1;
}

/* The state line; or, for a check that never wrote its answer (no state after a request, or still "checking"), what
 * its age says: under way, then failed. */
static void update_line(struct client *c)
{
	char l[400], p[512], run[25] = "unknown";
	long long now = time(NULL), since = 0;
	struct stat st;
	if (read_foreign_line(UPDATE_STATE, l, sizeof(l)) == 0) {
		if (sscanf(l, "checking running=%24s since=%18lld", run, &since) != 2 || since < 0 ||
		    now - since <= UPDATE_WAIT_S) {
			reply(c, "update %s", l);
			return;
		}
	} else {
		path(p, sizeof(p), UPDATE_REQUEST);
		if (lstat(p, &st) < 0) {
			reply(c, "update none");
			return;
		}
		since = st.st_mtime;
		if (now - since <= UPDATE_WAIT_S) {
			reply(c, "update checking running=%s since=%lld", run, since);
			return;
		}
	}
	reply(c, "update failed running=%s checked=%lld why=no-answer", run, since);
}

static int packages_here(void)
{
	char p[512];
	path(p, sizeof(p), PACKAGES_BIN);
	return access(p, X_OK) == 0;
}

static int packages_busy(void)
{
	char l[80];
	return read_line(PACKAGES_STATE, l, sizeof(l)) == 0 &&
	       (!strncmp(l, "checking", 8) || !strncmp(l, "downloading", 11) || !strncmp(l, "installing", 10));
}

/* A name as oqvr-packages takes it */
static int is_package(const char *s)
{
	return s[0] != '.' && s[0] != '_' && s[0] != '-' && s[0] && strlen(s) <= 64 &&
	       s[strspn(s, "abcdefghijklmnopqrstuvwxyz0123456789._-")] == 0;
}

/* oqvr-packages update WHAT in its unit; 0, or systemctl's status */
static int packages_start(const char *what)
{
	char bin[512], unit[160], out[OUT_MAX];
	char *argv[] = { bin, "--no-block", "start", unit, NULL };
	path(bin, sizeof(bin), SYSTEMCTL_BIN);
	snprintf(unit, sizeof(unit), PACKAGES_UNIT, what);
	return run(argv, out, sizeof(out), RUN_MAX_S);
}

/* The list's lines: without NAME all but the changes, with it that package's changes */
static void packages_list(struct client *c, const char *name)
{
	char p[512], l[512];
	size_t n = name ? strlen(name) : 0;
	FILE *f;
	path(p, sizeof(p), PACKAGES_LIST);
	f = fopen(p, "re");
	while (f && fgets(l, sizeof(l), f)) {
		l[strcspn(l, "\n")] = 0;
		if (strncmp(l, "change ", 7)) {
			if (!name)
				reply(c, "%s", l);
		} else if (name && !strncmp(l + 7, name, n) && l[7 + n] == ' ') {
			reply(c, "change %s", l + 8 + n);
		}
	}
	if (f)
		fclose(f);
}

static int v_packages(struct client *c, char **w, int nw)
{
	char l[80], bin[512], out[OUT_MAX], what[80];
	if (nw == 2 && !strcmp(w[1], "list")) {
		int t = read_line(PACKAGES_STREAM, l, sizeof(l)) == 0 && !strcmp(l, "testing");
		reply(c, "stream %s", t ? "testing" : "release");
		if (read_line(PACKAGES_LAST, l, sizeof(l)) == 0)
			reply(c, "last %s", l);
		packages_list(c, NULL);
		return reply(c, "ok");
	}
	if (nw == 3 && !strcmp(w[1], "changes") && is_package(w[2])) {
		packages_list(c, w[2]);
		return reply(c, "ok");
	}
	if (!packages_here())
		return reply(c, "err this image takes no updates");
	if (packages_busy())
		return reply(c, "err an update or a check is at work");
	if (nw == 3 && !strcmp(w[1], "stream") && (!strcmp(w[2], "release") || !strcmp(w[2], "testing"))) {
		char *argv[] = { bin, "stream", w[2], NULL };
		path(bin, sizeof(bin), PACKAGES_BIN);
		if (run(argv, out, sizeof(out), RUN_MAX_S) || packages_start("check"))
			return reply(c, "err the setting was not kept");
		return reply(c, "ok update stream %s", w[2]);
	}
	if (nw == 2 && (!strcmp(w[1], "all") || !strcmp(w[1], "back")))
		snprintf(what, sizeof(what), "%s", w[1]);
	else if (nw == 3 && !strcmp(w[1], "get") && is_package(w[2]))
		snprintf(what, sizeof(what), "get-%s", w[2]);
	else
		return reply(c, "err usage: update [check|list|changes NAME|all|back|get NAME|stream release|testing]");
	if (packages_start(what))
		return reply(c, "err the update did not start");
	say("update %s", what);
	return reply(c, "ok update started");
}

static int v_update(struct client *c, char **w, int nw)
{
	char p[512];
	int fd;
	if (nw == 1) {
		update_line(c);
		return reply(c, "ok");
	}
	if (nw != 2 || strcmp(w[1], "check"))
		return v_packages(c, w, nw);
	if (packages_here() && !packages_busy() && packages_start("check"))
		say("the package feed's check did not start");
	path(p, sizeof(p), UPDATE_BIN);
	if (access(p, X_OK) < 0)
		return reply(c, packages_here() ? "ok update check requested" : "err the release check is not installed");
	path(p, sizeof(p), UPDATE_REQUEST);
	fd = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0 || write(fd, "check\n", 6) != 6) {
		if (fd >= 0)
			close(fd);
		return reply(c, "err request: %s", strerror(errno));
	}
	close(fd);
	say("release check requested");
	return reply(c, "ok update check requested");
}

static int v_vol(struct client *c, char **w, int nw)
{
	char bin[512], out[OUT_MAX];
	char *argv[5] = { bin, NULL, NULL, NULL, NULL };
	int i = 1, rc;

	path(bin, sizeof(bin), VOL_BIN);
	if (nw < 2)
		return reply(c, "err usage: vol get|up|down [OUT] | vol set DB [OUT]");
	if (!strcmp(w[1], "get") || !strcmp(w[1], "up") || !strcmp(w[1], "down")) {
		argv[i++] = w[1];
	} else if (!strcmp(w[1], "set") && nw >= 3 && is_db(w[2])) {
		argv[i++] = w[1];
		argv[i++] = w[2];
	} else {
		return reply(c, "err usage: vol get|up|down [OUT] | vol set DB [OUT]");
	}
	if (nw > i) {
		if (nw > i + 1 || (strcmp(w[i], "headphone") && strcmp(w[i], "speaker")))
			return reply(c, "err output: headphone or speaker");
		argv[i] = w[i];
	}
	rc = run(argv, out, sizeof(out), RUN_MAX_S);
	reply_lines(c, "vol", out);
	return rc == 0 ? reply(c, "ok") : reply(c, "err oqvr-vol rc %d", rc);
}

static int client_cmd(struct client *c, const char *verb, const char *arg, const char *arg2)
{
	char bin[512], out[OUT_MAX];
	char *argv[5] = { bin, (char *)verb, (char *)arg, (char *)arg2, NULL };
	int rc;
	path(bin, sizeof(bin), CLIENT_BIN);
	rc = run(argv, out, sizeof(out), RUN_MAX_S);
	reply_lines(c, "app", out);
	return rc == 0 ? reply(c, "ok") : reply(c, "err oqvr-client rc %d", rc);
}

static void menu_push(int force_fd);
static int child_start(struct client *c, char **w, int nw, int (*fn)(struct client *, char **, int), pid_t *slot);
static int one_of(const char *s, const char *const *values);
static int set_setting(const char *name, const char *value);
static long now_s(void);

/* The menu closed from here: whatever runs next would start behind it. */
static void menu_close(const char *why)
{
	if (!g.menu_open)
		return;
	g.menu_open = 0;
	say("system menu closed (%s)", why);
	menu_push(-1);
}

/* Steam Link: running while SteamVR's service is the client (with or without a stream), ready where the image has the
 * launcher and the launch a SteamVR image, else NULL. */
static const char *steamlink_state(void)
{
	char l[512], p[512];
	if (read_line(CLIENT_CMD, l, sizeof(l)) == 0 && strstr(l, STEAMVR_SERVICE))
		return "running";
	path(p, sizeof(p), STEAMVR_BIN);
	return access(p, X_OK) == 0 && read_line(STEAMVR_ADDON, l, sizeof(l)) == 0 && l[0] ? "ready" : NULL;
}

/* Asks for a unit's start and closes the menu. */
static int unit_start(struct client *c, char *unit, const char *what)
{
	char bin[512], out[OUT_MAX];
	char *argv[] = { bin, "--no-block", "start", unit, NULL };
	path(bin, sizeof(bin), SYSTEMCTL_BIN);
	int rc = run(argv, out, sizeof(out), RUN_MAX_S);
	if (rc)
		return reply(c, "err systemctl rc %d", rc);
	menu_close(what);
	return reply(c, "ok %s starting", what);
}

static int steamlink_start(struct client *c)
{
	char bin[512], out[OUT_MAX];
	char *argv[] = { bin, "stream", "check", NULL };
	const char *st = steamlink_state(), *why, *l;
	if (!st)
		return reply(c, "err this launch has no SteamVR image");
	if (!strcmp(st, "running"))
		return reply(c, "err it runs already");
	path(bin, sizeof(bin), STEAMVR_BIN);
	if (run(argv, out, sizeof(out), RUN_MAX_S)) {
		/* its last line, without the program's name */
		size_t n = strlen(out);
		while (n && out[n - 1] == '\n')
			out[--n] = 0;
		l = strrchr(out, '\n');
		l = l ? l + 1 : out;
		why = strstr(l, "oqvr-steamvr: ") == l ? l + 14 : l;
		return reply(c, "err %.200s", why[0] ? why : "it cannot start");
	}
	return unit_start(c, STEAMLINK_UNIT, "steamlink");
}

/* 1 while WayVR's unit has a process. */
static int programs_ready(void)
{
	char l[64];
	return read_line(WAYVR_CGROUP, l, sizeof(l)) == 0 && !strcmp(l, "populated 1");
}

static int v_app(struct client *c, char **w, int nw)
{
	char lobby[512];
	const char *st;
	if (nw == 2 && !strcmp(w[1], "list")) {
		reply(c, "app lobby");
		if (steamlink_state())
			reply(c, "app steamlink");
		if (programs_ready())
			reply(c, "app programs");
		return reply(c, "ok");
	}
	if (nw == 2 && !strcmp(w[1], "status"))
		return client_cmd(c, "status", NULL, NULL);
	if (nw == 2 && !strcmp(w[1], "stop"))
		return client_cmd(c, "stop", "--no-wait", "menu");
	if (nw == 3 && !strcmp(w[1], "launch")) {
		if (!strcmp(w[2], "steamlink"))
			return steamlink_start(c);
		if (!strcmp(w[2], "programs"))
			return programs_ready() ? unit_start(c, PROGRAMS_UNIT, "programs") :
						  reply(c, "err WayVR does not run");
		if (strcmp(w[2], "lobby"))
			return reply(c, "err no app %s", w[2]);
		st = steamlink_state();
		if (st && !strcmp(st, "running")) {
			char p[512];
			path(p, sizeof(p), STEAMVR_STAY);
			unlink(p);
			return unit_start(c, LOBBY_BACK_UNIT, "lobby");
		}
		path(lobby, sizeof(lobby), LOBBY_CMD);
		return client_cmd(c, "start", lobby, NULL);
	}
	return reply(c, "err usage: app list|status|stop|launch NAME");
}

static int v_sleep(struct client *c)
{
	char st[256], p[512];
	int fd;
	if (read_line(SLEEP_DIR "/state", st, sizeof(st)) < 0)
		return reply(c, "err the sleep daemon does not run");
	if (strncmp(st, "state=awake ", 12) || strstr(st, "mode=observe"))
		return reply(c, "err the sleep daemon is not awake and active (%s)", st);
	path(p, sizeof(p), SLEEP_DIR "/request");
	fd = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0 || write(fd, "sleep\n", 6) != 6) {
		if (fd >= 0)
			close(fd);
		return reply(c, "err request: %s", strerror(errno));
	}
	close(fd);
	say("sleep requested");
	menu_close("sleep");
	return reply(c, "ok sleep requested");
}

static int v_return(struct client *c)
{
	char p[512], tmp[512];
	int fd, done = 0;
	/* The return starts on the file's existence, so its line is written under another name first and linked into
	 * place (never over an earlier request); if that fails, the file alone is still the request. */
	path(p, sizeof(p), RETURN_FILE);
	path(tmp, sizeof(tmp), RETURN_FILE ".menud");
	unlink(tmp);
	fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0644);
	if (fd >= 0) {
		done = write(fd, "menu\n", 5) == 5;
		close(fd);
		done = done && (link(tmp, p) == 0 || errno == EEXIST);
		unlink(tmp);
	}
	if (!done) {
		fd = open(p, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644);
		if (fd < 0)
			return reply(c, "err return request: %s", strerror(errno));
		close(fd);
	}
	say("return to Android requested");
	return reply(c, "ok return requested");
}

/* --- a start without the app: its lock, and the way to Android ------------------------------------------------- */

static int here(const char *rel)
{
	char p[512];
	path(p, sizeof(p), rel);
	return access(p, F_OK) == 0;
}

/* Whether power-on can be set to Android from here: Linux is its choice, and the field can be written. A block device
 * is not written in this release (as oqvr-choice). */
static int android_can(void)
{
	char bin[512], misc[512], out[OUT_MAX];
	char *argv[] = { bin, misc, "show", NULL };
	struct stat st;

	path(bin, sizeof(bin), CHOICE_BIN);
	path(misc, sizeof(misc), MISC);
	return access(bin, X_OK) == 0 && stat(misc, &st) == 0 && S_ISREG(st.st_mode) &&
	       run(argv, out, sizeof(out), RUN_MAX_S) == 0 && !strncmp(out, "linux", 5);
}

static int v_return_android(struct client *c)
{
	char bin[512], misc[512], out[OUT_MAX];
	char *argv[] = { bin, misc, "android", NULL };

	if (!here(ENDED_FILE) || !android_can())
		return reply(c, "err Android cannot be set for power-on here");
	path(bin, sizeof(bin), CHOICE_BIN);
	path(misc, sizeof(misc), MISC);
	/* writes: the power-on choice in misc (oqvr-choice android), before anything ends */
	if (run(argv, out, sizeof(out), RUN_MAX_S))
		return reply(c, "err power-on still starts Linux");
	say("Android at power-on");
	return v_return(c);
}

/* oqvr-state VERB with the PINs through a pipe, in a child of its own: 1 ok, 0 not (its words in out), -1 not run and said */
static int state_pin(struct client *c, char *verb, const char *a, const char *b, char *out)
{
	char bin[512];
	int in[2], from[2], status = -1;
	size_t got = 0;
	ssize_t n;
	pid_t pid;

	path(bin, sizeof(bin), STATE_BIN);
	if (pipe2(in, O_CLOEXEC) < 0 || pipe2(from, O_CLOEXEC) < 0)
		return reply(c, "err no pipe");
	/* at most a request line: it fits in the pipe */
	if (dprintf(in[1], "%s%s%s\n", a, b ? " " : "", b ? b : "") < 0)
		return reply(c, "err no pipe");
	close(in[1]);
	pid = fork();
	if (pid < 0)
		return reply(c, "err no process");
	if (pid == 0) {
		char *argv[] = { bin, verb, NULL };
		dup2(in[0], 0);
		dup2(from[1], 1);
		execve(bin, argv, ENV);
		_exit(127);
	}
	close(from[1]);
	while (got < OUT_MAX - 1 && (n = read(from[0], out + got, OUT_MAX - 1 - got)) > 0)
		got += (size_t)n;
	out[got] = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	out[strcspn(out, "\n")] = 0;
	return WIFEXITED(status) && !WEXITSTATUS(status) && !strcmp(out, "ok") ? 1 : 0;
}

static int lock_pin(struct client *c, char **w, int nw)
{
	char out[OUT_MAX] = "";
	int left;

	(void)nw;
	switch (state_pin(c, "pin", w[2], w[3], out)) {
	case 1: return reply(c, "ok");
	case 0: break;
	default: return -1;
	}
	if (sscanf(out, "left %d", &left) == 1)
		return reply(c, "err Wrong PIN. %d tries left.", left);
	return reply(c, "err %.120s", out[0] ? out : "the PIN could not be changed");
}

static int lock_try(struct client *c, char **w, int nw)
{
	char sleep[512], out[OUT_MAX] = "";

	(void)nw;
	switch (state_pin(c, "try", w[2], NULL, out)) {
	case 1: break;
	case 0: return reply(c, "err %s", strncmp(out, "left ", 5) ? "the PIN could not be checked" : out);
	default: return -1;
	}
	/* what the sleep froze goes on */
	path(sleep, sizeof(sleep), SLEEP_BIN);
	char *argv[] = { sleep, "thaw", NULL };
	run(argv, out, sizeof(out), RUN_MAX_S);
	return reply(c, "ok");
}

static int v_lock(struct client *c, char **w, int nw)
{
	char bin[512], out[OUT_MAX];

	if (nw == 1) {
		reply(c, "lock %s", here(LOCK_FILE) ? "on" : "off");
		return reply(c, "ok");
	}
	if (nw == 2 && !strcmp(w[1], "now")) {
		char *argv[] = { bin, "lock", "the menu", NULL };
		if (!here(LOCK_PIN))
			return reply(c, "err there is no PIN on this start");
		path(bin, sizeof(bin), STATE_BIN);
		run(argv, out, sizeof(out), RUN_MAX_S);
		return reply(c, here(LOCK_FILE) ? "ok" : "err not locked");
	}
	if (nw == 3 && !strcmp(w[1], "try") && is_uint(w[2], 12)) {
		if (!here(LOCK_FILE))
			return reply(c, "ok");
		return g.job_child ? reply(c, "err busy") : child_start(c, w, nw, lock_try, &g.job_child);
	}
	/* The rest is for an open headset; behind the lock only the PIN is */
	if (here(LOCK_FILE) || !here(LOCK_PIN))
		return reply(c, "err locked, or without a PIN");
	if (nw == 3 && !strcmp(w[1], "after") && is_uint(w[2], 5) && atoi(w[2]) >= 60 && atoi(w[2]) <= 86400)
		return set_setting("lock_after", w[2]) < 0 ? reply(c, "err not kept: %s", strerror(errno)) : reply(c, "ok");
	if (nw == 4 && !strcmp(w[1], "pin") && is_uint(w[2], 12) && is_uint(w[3], 12))
		return g.job_child ? reply(c, "err busy") : child_start(c, w, nw, lock_pin, &g.job_child);
	return reply(c, "err usage: lock [now | try PIN | after SECONDS | pin OLD NEW]");
}

/* What is answered behind the lock */
static int lock_lets(char **w)
{
	static const char *const V[] = { "ping", "warn", "watch", "lock", "sleep", "return", NULL };
	return one_of(w[0], V);
}

static int usb_unit(char *verb)
{
	char bin[512], out[OUT_MAX];
	char *argv[] = { bin, "--no-block", verb, USB_UNIT, NULL };

	path(bin, sizeof(bin), SYSTEMCTL_BIN);
	return run(argv, out, sizeof(out), RUN_MAX_S);
}

static int usb_can(void)
{
	char p[512];
	struct statfs s;

	if (!here(USB_BIN))
		return 0;
	if (here(ENDED_FILE))
		return 1;
	path(p, sizeof(p), USB_HOME);
	return statfs(p, &s) == 0 && s.f_type == EXT4_SUPER_MAGIC;
}

static int v_usb(struct client *c, char **w, int nw)
{
	if (!usb_can())
		return reply(c, "err no USB interface on this start");
	if (nw == 2 && (!strcmp(w[1], "on") || !strcmp(w[1], "off"))) {
		int rc = usb_unit(!strcmp(w[1], "on") ? "start" : "stop");
		return rc ? reply(c, "err systemctl rc %d", rc) : reply(c, "ok");
	}
	return reply(c, "err usage: usb on|off");
}

/* The lock's silence: at once, again every few seconds for what a stream switched on meanwhile (not asleep: nothing
 * starts then), and undone with the PIN, or by a daemon that starts after it. */
static void mute_tick(int changed)
{
	char bin[512], out[OUT_MAX];
	char *argv[] = { bin, g.locked ? "mute" : "unmute", NULL };
	long now = now_s();

	if (!here(ENDED_FILE) || (!g.locked && !g.muted))
		return;
	if (!changed && (now - g.muted_at < (g.locked ? MUTE_EVERY_S : UNMUTE_EVERY_S) || (g.locked && here(ASLEEP))))
		return;
	g.muted_at = now;
	path(bin, sizeof(bin), VOL_BIN);
	if (g.locked)
		g.muted = 1;
	int bad = run(argv, out, sizeof(out), RUN_MAX_S) != 0;
	if (bad && !g.mute_bad)
		say("%s: %.120s", argv[1], out);
	g.mute_bad = bad;
	if (!bad && !g.locked)
		g.muted = 0;
}

static void lock_status(struct client *c)
{
	char l[256];

	if (!here(LOCK_FILE) && usb_can())
		reply(c, "usb %s", here(USB_DIR) ? "on" : "off");
	if (!here(ENDED_FILE))
		return;
	reply(c, "lock %s", here(LOCK_FILE) ? "on" : "off");
	reply(c, "android %s", android_can() ? "yes" : "no");
	if (here(LOCK_PIN) && !here(LOCK_FILE))
		reply(c, "lock after %s", read_line(USER_DIR "/lock_after", l, sizeof(l)) == 0 && is_uint(l, 5) ? l : LOCK_AFTER);
	if (read_line(ENDED_FILE, l, sizeof(l)) == 0 && l[0])
		reply(c, "ended %.160s", l);
}

/* The user's sound settings, as the lobby reads them: a file's first word if it is one of the values, else the
 * default (the first value). */
static const char *const AUDIO_VALUES[] = { "speaker", "headphone", "bluetooth", "off", NULL };
static const char *const MIC_VALUES[] = { "on", "off", NULL };

static const char *setting(const char *name, const char *const *values)
{
	char rel[64], l[64];
	snprintf(rel, sizeof(rel), USER_DIR "/%s", name);
	if (read_line(rel, l, sizeof(l)) == 0) {
		l[strcspn(l, " \t")] = 0;
		for (int i = 0; values[i]; i++)
			if (!strcmp(l, values[i]))
				return values[i];
	}
	return values[0];
}

/* One line as the file NAME of a directory, under another name first */
static int put_line(const char *dir_rel, const char *name, const char *value)
{
	char dir[512], p[528], tmp[536];
	struct stat st;
	int fd, ok;
	size_t n = strlen(value);
	path(dir, sizeof(dir), dir_rel);
	if (lstat(dir, &st) < 0)
		return -1;
	if (!S_ISDIR(st.st_mode)) {
		errno = ENOTDIR;
		return -1;
	}
	snprintf(p, sizeof(p), "%s/%s", dir, name);
	snprintf(tmp, sizeof(tmp), "%s.new", p);
	unlink(tmp);
	fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0)
		return -1;
	ok = write(fd, value, n) == (ssize_t)n && write(fd, "\n", 1) == 1;
	ok = close(fd) == 0 && ok;
	if (!ok || rename(tmp, p) < 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

static int set_setting(const char *name, const char *value) { return put_line(USER_DIR, name, value); }

static int mkdirs(const char *p, mode_t mode);

/* A line kept for the next start of Linux, where there is storage */
static int keep_line(const char *name, const char *value)
{
	char dir[512];
	struct stat st;
	path(dir, sizeof(dir), STORE_DIR);
	if (lstat(dir, &st) < 0 && mkdirs(dir, 0755) < 0)
		return -1;
	return put_line(STORE_DIR, name, value);
}

static int one_of(const char *s, const char *const *values)
{
	for (int i = 0; values[i]; i++)
		if (!strcmp(s, values[i]))
			return 1;
	return 0;
}

static int v_sound(struct client *c, char **w, int nw)
{
	const char *name;
	if (nw == 1) {
		reply(c, "sound out %s mic %s", setting("audio", AUDIO_VALUES), setting("mic", MIC_VALUES));
		return reply(c, "ok");
	}
	if (nw == 3 && !strcmp(w[1], "out") && one_of(w[2], AUDIO_VALUES))
		name = "audio";
	else if (nw == 3 && !strcmp(w[1], "mic") && one_of(w[2], MIC_VALUES))
		name = "mic";
	else
		return reply(c, "err usage: sound | sound out speaker|headphone|bluetooth|off | sound mic on|off");
	if (set_setting(name, w[2]) < 0)
		return reply(c, "err the user's settings (" USER_DIR "): %s", strerror(errno));
	say("sound setting %s %s", w[1], w[2]);
	return reply(c, "ok sound %s %s from the next start", w[1], w[2]);
}

/* The rate of applications: the lobby and Steam Link read it at their start. */
static const char *const RATE_VALUES[] = { "120", "90", "72", NULL };

static int v_rate(struct client *c, char **w, int nw)
{
	int kept;
	if (nw != 2 || !one_of(w[1], RATE_VALUES))
		return reply(c, "err usage: rate 72|90|120");
	if (set_setting("display_rate", w[1]) < 0)
		return reply(c, "err the user's settings (" USER_DIR "): %s", strerror(errno));
	kept = keep_line("display-rate", w[1]) == 0;
	say("rate %s%s", w[1], kept ? "" : ", not kept");
	return reply(c, "ok rate %s from the next start", w[1]);
}

/* The user's PC: its host in host ("" if none is set), its port. */
static void pc_now(char *host, size_t n, int *port)
{
	char *q;
	*port = 9757; /* the lobby's: Steam Link has none */
	if (read_line(USER_DIR "/pc_address", host, n) < 0)
		return;
	host[strcspn(host, " \t")] = 0;
	q = strrchr(host, ':');
	if (q) {
		*q++ = 0;
		if (is_uint(q, 5) && atoi(q) > 0 && atoi(q) < 65536)
			*port = atoi(q);
	}
}

static void pc_line(struct client *c)
{
	char host[270];
	int port;
	pc_now(host, sizeof(host), &port);
	reply(c, "pc address %s %s", host[0] ? host : "-", is_pc(host) ? "yes" : "no");
}

/* The app's mark of its own last change of the PC: hex digits it makes up at each. A change made here is kept with it, so
 * that a later change in the app, which has a new mark, wins (oqvr-bringup volume, the app after the return). */
static int pc_mark(char *mark, size_t n)
{
	return read_line(USER_DIR "/pc_set", mark, n) == 0 && strlen(mark) == 16 &&
	       strspn(mark, "0123456789abcdef") == 16 ? 0 : -1;
}

static int pc_set(struct client *c, const char *addr)
{
	char host[270], line[80], mark[32];
	int port, kept = 0;
	size_t n;

	if (!is_pc(addr))
		return reply(c, "err not a PC's address on a private network (10.x, 172.16.x to 172.31.x, 192.168.x)");
	pc_now(host, sizeof(host), &port);
	n = (size_t)snprintf(line, sizeof(line), "%s:%d", addr, port);
	if (set_setting("pc_address", line) < 0)
		return reply(c, "err the user's settings (" USER_DIR "): %s", strerror(errno));
	if (pc_mark(mark, sizeof(mark)) == 0) {
		snprintf(line + n, sizeof(line) - n, " %s", mark);
		kept = put_line("/tmp/oqvr", "pc-address", line) == 0;
		if (keep_line("pc-address", line) < 0)
			say("pc: not kept on the storage: %s", strerror(errno));
	}
	/* Without the address: the log is kept */
	say("pc set%s", kept ? "" : ", for this start only");
	return reply(c, "ok pc set%s", kept ? "" : " for this start only");
}

/* In a child of its own: the search takes some seconds. */
static int v_pc_find(struct client *c, char **w, int nw)
{
	char bin[512], out[OUT_MAX], *save = NULL, *l, *name;
	char *argv[] = { bin, "start", FIND_UNIT, NULL };
	int n = 0;

	(void)w;
	(void)nw;
	path(bin, sizeof(bin), SYSTEMCTL_BIN);
	if (run(argv, out, sizeof(out), RUN_MAX_S))
		return reply(c, "err the search did not run");
	if (read_foreign(FIND_LIST, out, sizeof(out)) == 0)
		for (l = strtok_r(out, "\n", &save); l && n < FOUND_MAX; l = strtok_r(NULL, "\n", &save)) {
			name = strchr(l, ' ');
			if (name)
				*name++ = 0;
			if (is_pc(l)) {
				reply(c, "found %s %.40s", l, name && *name ? name : "?");
				n++;
			}
		}
	return reply(c, "ok");
}

/* What a report that was cut left behind: files only, in a folder that only v_report fills */
static void report_clean(void)
{
	char tmp[512], rmbin[512], out[OUT_MAX];
	char *rm[] = { rmbin, "-rf", tmp, NULL };
	struct stat st;

	path(tmp, sizeof(tmp), REPORT_NEW);
	if (lstat(tmp, &st) < 0)
		return;
	path(rmbin, sizeof(rmbin), "/bin/rm");
	run(rm, out, sizeof(out), RUN_MAX_S);
}

static int synced(const char *p)
{
	int fd = open(p, O_RDONLY | O_CLOEXEC), rc, e;

	if (fd < 0)
		return -1;
	rc = fsync(fd);
	e = errno;
	close(fd);
	errno = e;
	return rc;
}

static int report_failed(struct client *c, int full, const char *why)
{
	report_clean();
	say("report: %s", full ? "the storage is full" : why);
	return full ? reply(c, "err the storage is full, no new report") : reply(c, "err no new report (%s)", why);
}

/* In a child of its own. One report is kept: the new one is made beside it, and the old one goes once the new one is
 * whole and on the storage. */
static int v_report(struct client *c, char **w, int nw)
{
	char bin[512], dir[512], tmp[512], from[1100], to[1100], out[OUT_MAX], why[160], *l;
	char *argv[] = { bin, tmp, NULL };
	struct dirent *e;
	struct stat st;
	DIR *d;
	int rc;

	(void)w;
	(void)nw;
	path(bin, sizeof(bin), REPORT_BIN);
	path(dir, sizeof(dir), REPORT_DIR);
	path(tmp, sizeof(tmp), REPORT_NEW);
	if (access(bin, X_OK) < 0)
		return reply(c, "err this image makes no report");
	report_clean();
	if (mkdirs(dir, 0700) < 0 || mkdir(tmp, 0700) < 0)
		return report_failed(c, errno == ENOSPC, strerror(errno));
	rc = run(argv, out, sizeof(out), REPORT_MAX_S - RUN_MAX_S);
	l = strrchr(out, '/');
	if (rc || !l) {
		snprintf(why, sizeof(why), "oqvr-report rc %d", rc);
		return report_failed(c, strstr(out, "o space left") != NULL, why);
	}
	l[strcspn(l, "\n")] = 0;
	snprintf(from, sizeof(from), "%s%s", tmp, l);
	snprintf(to, sizeof(to), "%s%s", dir, l);
	if (stat(from, &st) < 0 || !S_ISREG(st.st_mode) || !st.st_size)
		return report_failed(c, 0, "it is empty");
	if (synced(from) < 0 || rename(from, to) < 0 || synced(dir) < 0)
		return report_failed(c, errno == ENOSPC, strerror(errno));
	report_clean();
	d = opendir(dir);
	while (d && (e = readdir(d)))
		if (!strncmp(e->d_name, "oqvr-report-", 12) && strcmp(e->d_name, l + 1))
			unlinkat(dirfd(d), e->d_name, 0);
	if (d)
		closedir(d);
	say("report: %s", l + 1);
	return reply(c, "ok " REPORT_DIR "%s", l);
}

/* The zone's offset from UTC in seconds at NOW, as the app found it in Android at the launch: "OFFSET", or "OFFSET TIME
 * OFFSET2" with the next change of the clocks. */
static int zone_offset(const char *text, long long now, int *off)
{
	long long at = 0;
	int a, b = 0, n = sscanf(text, "%7d %15lld %7d", &a, &at, &b);
	if (n != 1 && n != 3)
		return -1;
	*off = n == 3 && now >= at ? b : a;
	return *off >= -14 * 3600 && *off <= 14 * 3600 ? 0 : -1;
}

/* The time of day, only when it is right: from a time server, and in the user's zone. */
static void clock_line(struct client *c)
{
	char l[80], p[512];
	time_t now = time(NULL);
	struct tm tm;
	int off;
	path(p, sizeof(p), SYNCED);
	if (now < CLOCK_FLOOR || access(p, F_OK) < 0 || read_line(USER_DIR "/utc_offset", l, sizeof(l)) < 0 || zone_offset(l, now, &off) < 0)
		return;
	now += off;
	if (gmtime_r(&now, &tm))
		reply(c, "clock %02d:%02d", tm.tm_hour, tm.tm_min);
}

static const char *const WPA_KEYS[] = { "wpa_state=", "ssid=", "id=", "ip_address=", "key_mgmt=", "freq=", NULL };

static void wifi_status_wpa(struct client *c)
{
	char a[2048], *save = NULL, *l;
	int k;
	if (wpa("STATUS", a, sizeof(a)) < 0) {
		reply(c, "wifi none");
		return;
	}
	for (l = strtok_r(a, "\n", &save); l; l = strtok_r(NULL, "\n", &save))
		for (k = 0; WPA_KEYS[k]; k++)
			if (!strncmp(l, WPA_KEYS[k], strlen(WPA_KEYS[k])))
				reply(c, "wifi %s", l);
}

/* NetworkManager has wlan0. */
static int nm_mode(void)
{
	char p[512];
	path(p, sizeof(p), NM_MARK);
	return access(p, F_OK) == 0;
}

/* A wifi request with wpa_supplicant alone: what it says, and forget */
static int v_wifi_wpa(struct client *c, char **w, int nw)
{
	char a[8192], cmd[64], *save = NULL, *l, hex[80];
	const char *flags;
	int id;
	if (nw == 2 && !strcmp(w[1], "status")) {
		wifi_status_wpa(c);
		return reply(c, "ok");
	}
	if (nw == 2 && !strcmp(w[1], "list")) {
		if (wpa("SCAN_RESULTS", a, sizeof(a)) < 0)
			return reply(c, "err wpa_supplicant not reachable");
		for (l = strtok_r(a, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
			/* bssid, frequency, signal level, flags, ssid (tab-separated; the SSID is escaped, no tab) */
			char *f[5], *s = l;
			int k = 0;
			if (!strncmp(l, "bssid", 5))
				continue;
			while (k < 5 && s) {
				f[k++] = s;
				s = k < 5 ? strchr(s, '\t') : NULL;
				if (s)
					*s++ = 0;
			}
			if (k < 4)
				continue;
			ssid_text_to_hex(k == 5 ? f[4] : "", hex, sizeof(hex));
			reply(c, "net %s %s %s %s %s", f[0], f[1], f[2], f[3], hex[0] ? hex : "-");
		}
		return reply(c, "ok");
	}
	if (nw == 2 && !strcmp(w[1], "saved")) {
		if (wpa("LIST_NETWORKS", a, sizeof(a)) < 0)
			return reply(c, "err wpa_supplicant not reachable");
		for (l = strtok_r(a, "\n", &save); l; l = strtok_r(NULL, "\n", &save))
			if ((id = saved_line(l, hex, sizeof(hex), &flags)) >= 0)
				reply(c, "saved %d %s %s", id, hex[0] ? hex : "-", flags);
		return reply(c, "ok");
	}
	if (nw == 3 && !strcmp(w[1], "forget")) {
		id = is_uint(w[2], 6) ? atoi(w[2]) : -1;
		int have = id < 0 ? 0 : network_saved(id);
		if (have < 0)
			return reply(c, "err wpa_supplicant not reachable");
		if (!have)
			return reply(c, "err no such saved network");
		snprintf(cmd, sizeof(cmd), "REMOVE_NETWORK %d", id);
		if (wpa_ok(cmd) < 0)
			return reply(c, "err remove refused");
		say("wifi forget: network %d removed from wpa_supplicant's memory", id);
		return reply(c, "ok");
	}
	/* The menu knows these words: it then offers no scan and no joining. */
	return reply(c, "err the Wi-Fi changes are off: NetworkManager does not run");
}

/* oqvr-wifi as this process, its answer straight to the client, the words after `connect` on its standard input */
static void exec_wifi(struct client *c, char **w, int nw)
{
	int join = !strcmp(w[1], "connect"), p[2], k;
	char bin[512];

	if (pipe2(p, O_CLOEXEC) < 0)
		return;
	/* at most a request line: it fits in the pipe */
	for (k = 2; join && k < nw; k++)
		if (write(p[1], w[k], strlen(w[k])) < 0 || write(p[1], k + 1 < nw ? " " : "\n", 1) < 0)
			return;
	close(p[1]);
	if (dup2(p[0], 0) < 0 || dup2(c->fd, 1) < 0 || dup2(g.log_fd, 2) < 0)
		return;
	setsid();
	signal(SIGPIPE, SIG_DFL);
	path(bin, sizeof(bin), WIFI_BIN);
	char *argv[] = { bin, w[1], !join && nw == 3 ? w[2] : NULL, NULL };
	execve(bin, argv, ENV);
}

/* A wifi request: a child of its own answers it */
static int v_wifi(struct client *c, char **w, int nw)
{
	static const struct {
		const char *verb;
		int words[2];
	} V[] = { { "status", { 2, 2 } }, { "list", { 2, 2 } }, { "saved", { 2, 2 } }, { "scan", { 2, 2 } },
		  { "forget", { 3, 3 } }, { "connect", { 3, 7 } } };
	size_t i;
	int k, change;
	pid_t pid;

	for (i = 0; nw > 1 && i < sizeof(V) / sizeof(V[0]) && strcmp(w[1], V[i].verb); i++)
		;
	if (nw < 2 || i == sizeof(V) / sizeof(V[0]) || nw < V[i].words[0] || nw > V[i].words[1])
		return reply(c, "err usage: wifi status|list|saved|scan|forget ID|connect SSIDHEX "
				"[PASSHEX | peap|ttls USERHEX PASSHEX SERVER]");
	if (!nm_mode())
		return v_wifi_wpa(c, w, nw);
	change = !strcmp(w[1], "connect") || !strcmp(w[1], "forget");
	if (change && g.wifi_child)
		return reply(c, "err busy with another network, try again in a moment");
	if (!strcmp(w[1], "connect"))
		say("wifi connect: %s", nw == 3 ? "no password given" : nw == 4 ? "with a password" : "with a user name");
	pid = fork();
	if (pid < 0)
		return reply(c, "err no process: %s", strerror(errno));
	if (pid == 0) {
		/* Not the others' connections: they would stay open while this runs */
		for (k = 0; k < CLIENTS_MAX; k++)
			if (&g.cl[k] != c && g.cl[k].fd >= 0)
				close(g.cl[k].fd);
		close(g.lfd);
		exec_wifi(c, w, nw);
		reply(c, "err " WIFI_BIN ": %s", strerror(errno));
		_exit(0);
	}
	c->child = pid;
	if (change)
		g.wifi_child = pid;
	return 0;
}

/* The "volume ..." line of the handoff's status TEXT (after the word, printable only) into out; "" if none */
static void volume_line(const char *text, char *out, size_t n)
{
	const char *l = text;
	out[0] = 0;
	while (l && *l) {
		if (!strncmp(l, "volume ", 7)) {
			size_t k = 0;
			for (l += 7; *l && *l != '\n' && k + 1 < n; l++)
				out[k++] = (*l >= 0x20 && *l < 0x7f) ? *l : '?';
			out[k] = 0;
			return;
		}
		l = strchr(l, '\n');
		if (l)
			l++;
	}
}

/* Where DEV is mounted, from the mount table TEXT (the first mount point, printable only), into out; "" if not */
static void mount_point(const char *text, const char *dev, char *out, size_t n)
{
	size_t dl = strlen(dev);
	const char *l = text;
	out[0] = 0;
	while (l && *l) {
		if (!strncmp(l, dev, dl) && l[dl] == ' ') {
			size_t k = 0;
			for (l += dl + 1; *l && *l != ' ' && *l != '\n' && k + 1 < n; l++)
				out[k++] = (*l >= 0x20 && *l < 0x7f) ? *l : '?';
			out[k] = 0;
			return;
		}
		l = strchr(l, '\n');
		if (l)
			l++;
	}
}

/* The read-write volume's state: reads only */
static void volume_status(struct client *c)
{
	static char mounts[65536];
	char p[512], text[4096], line[256], mnt[256];
	FILE *f;
	size_t got;
	path(p, sizeof(p), HANDOFF_STATUS);
	f = fopen(p, "re");
	if (!f) {
		reply(c, "volume none (no userdata handoff)");
		return;
	}
	got = fread(text, 1, sizeof(text) - 1, f);
	fclose(f);
	text[got] = 0;
	volume_line(text, line, sizeof(line));
	if (!line[0]) {
		reply(c, "volume none (no volume line)");
		return;
	}
	path(p, sizeof(p), MOUNTS);
	mnt[0] = 0;
	f = fopen(p, "re");
	if (f) {
		got = fread(mounts, 1, sizeof(mounts) - 1, f);
		fclose(f);
		mounts[got] = 0;
		mount_point(mounts, VOL_DEV, mnt, sizeof(mnt));
	}
	if (mnt[0])
		reply(c, "volume %s; mounted on %s", line, mnt);
	else
		reply(c, "volume %s; not mounted", line);
}

/* --- Bluetooth ------------------------------------------------------------------------------------------------ */

/* oqvr-bt's own state, with the controller there: "full" means that the actions work. Reads only */
static const char *bt_mode(void)
{
	char p[512], l[16];
	struct stat st;
	if (read_line(BT_QUERY_ONLY, l, sizeof(l)) == 0 && l[0] == 'Y')
		return "query-only";
	if (read_line(BT_UP, l, sizeof(l)) < 0)
		return "off";
	if (strcmp(l, "up"))
		return !strcmp(l, "stopping") ? "stopping" : "starting";
	path(p, sizeof(p), BT_HCI);
	return lstat(p, &st) == 0 ? "full" : "off";
}

/* A device address AA:BB:CC:DD:EE:FF at s, ended by a blank or the string's end, upper-cased into out (18 bytes) */
static int bdaddr(const char *s, char *out)
{
	int i;
	for (i = 0; i < 17; i++) {
		if (i % 3 == 2 ? s[i] != ':' : hexval(s[i]) < 0)
			return -1;
		out[i] = (char)(s[i] >= 'a' && s[i] <= 'f' ? s[i] - 'a' + 'A' : s[i]);
	}
	out[17] = 0;
	return s[17] == 0 || s[17] == ' ' ? 0 : -1;
}

struct btdev {
	char addr[18];
	char name[49];
	int paired, connected;
	int dbm, order; /* for the sorting */
};

/* The "Device ADDR NAME" lines of bluetoothctl's TEXT (a line may start with terminal control sequences; event lines
 * such as "[CHG] Device ..." are not device lines) merged into devs (n so far, at most BT_DEVS_MAX; *more counts the
 * ones beyond that); with which 1 they are paired, 2 connected. The new count. */
static int bt_devices(char *text, struct btdev *devs, int n, int which, int *more)
{
	char *save = NULL, *l;
	for (l = strtok_r(text, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
		char addr[18];
		int k;
		while (*l == '\r' || *l == 27) {
			if (*l++ == 27 && *l == '[') {
				for (l++; (*l >= '0' && *l <= '9') || *l == ';'; l++)
					;
				if (*l)
					l++;
			}
		}
		if (strncmp(l, "Device ", 7) || bdaddr(l + 7, addr) < 0)
			continue;
		for (k = 0; k < n && strcmp(devs[k].addr, addr); k++)
			;
		if (k == n) {
			if (n == BT_DEVS_MAX) {
				++*more;
				continue;
			}
			memset(&devs[n], 0, sizeof(devs[n]));
			memcpy(devs[n].addr, addr, sizeof(addr));
			const char *s = l + 7 + 17;
			size_t m = 0;
			if (*s == ' ')
				s++;
			for (; *s && *s != '\r' && m + 1 < sizeof(devs[n].name); s++)
				devs[n].name[m++] = (*s >= 0x20 && *s < 0x7f) ? *s : '?';
			n++;
		}
		if (which == 1)
			devs[k].paired = 1;
		else if (which == 2)
			devs[k].connected = 1;
	}
	return n;
}

/* bluetoothctl names a device without a name by its address */
static int bt_named(const struct btdev *d)
{
	int i;
	for (i = 0; i < 17; i++)
		if (d->name[i] != (i % 3 == 2 ? '-' : d->addr[i]))
			return d->name[0] != 0;
	return d->name[17] != 0;
}

/* Connected, paired, seen with a name, seen without; then by signal; then as bluetoothctl had them */
static int bt_cmp(const void *a, const void *b)
{
	const struct btdev *x = a, *y = b;
	int cx = x->connected ? 0 : x->paired ? 1 : bt_named(x) ? 2 : 3;
	int cy = y->connected ? 0 : y->paired ? 1 : bt_named(y) ? 2 : 3;
	if (cx != cy)
		return cx - cy;
	return x->dbm != y->dbm ? y->dbm - x->dbm : x->order - y->order;
}

/* The RSSI of `bluetoothctl info` ("RSSI: 0xffffffc4 (-60)", or the number alone), 0 if there is none */
static int bt_rssi(const char *text)
{
	const char *s = strstr(text, "RSSI: "), *e;
	int v;
	if (!s)
		return 0;
	e = s + strcspn(s, "\r\n");
	while (e > s && *e != '-')
		e--;
	v = atoi(e);
	return v < 0 && v >= -127 ? v : 0;
}

/* bluetoothctl with up to four arguments (the first NULL ends them); as run() */
static int btctl(char *out, size_t n, int max_s, const char *a1, const char *a2, const char *a3, const char *a4)
{
	char bin[512];
	path(bin, sizeof(bin), BTCTL_BIN);
	char *argv[] = { bin, (char *)a1, (char *)a2, (char *)a3, (char *)a4, NULL };
	return run(argv, out, n, max_s);
}

/* Why bluetoothctl failed, from what it printed (rc and max_s as run() had them), in words for the menu. */
static const char *bt_why(const char *out, int rc, int max_s, char *buf, size_t n)
{
	static const char *const why[][2] = {
		{ "Request PIN code", "this device wants a PIN typed on the headset, which is not possible" },
		{ "Request passkey", "this device wants a code typed on the headset, which is not possible" },
		{ " not available", "the device is not in reach any more, scan again" },
		{ "ConnectionAttemptFailed", "the device does not answer (is it on and near?)" },
		{ "page-timeout", "the device does not answer (is it on and near?)" },
		{ "AuthenticationTimeout", "the device did not finish the pairing" },
		{ "AuthenticationRejected", "the device refused the pairing" },
		{ "AuthenticationCanceled", "the device ended the pairing" },
		{ "AuthenticationFailed", "the pairing failed (is the device in pairing mode?)" },
		{ "key-missing", "the device forgot this headset: forget it here and pair again" },
		{ "profile-unavailable", "the device has nothing this headset can use now" },
		{ "connection-refused", "the device refused the connection" },
		{ "by-remote", "the device ended the connection" },
		{ "NotReady", "Bluetooth is not on" },
		{ "not-powered", "Bluetooth is not on" },
		{ "InProgress", "busy, try again in a moment" },
		{ "connection-busy", "busy, try again in a moment" },
	};
	const char *s;
	size_t k;

	for (k = 0; k < sizeof(why) / sizeof(why[0]); k++)
		if (strstr(out, why[k][0]))
			return why[k][1];
	if (rc < 0 && strstr(out, "Waiting to connect to bluetoothd"))
		return "the Bluetooth service does not answer";
	if (rc < 0)
		snprintf(buf, n, "no answer in %d s", max_s);
	else if ((s = strstr(out, "Failed to ")))
		snprintf(buf, n, "%.*s", (int)strcspn(s, "\r\n\033"), s);
	else
		snprintf(buf, n, "bluetoothctl rc %d", rc);
	return buf;
}

static long now_s(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec;
}

/* bt list */
static int bt_list(struct client *c)
{
	/* The ones the user has something to do with first: they are never the ones beyond the limit */
	static const char *const which[3] = { "Connected", "Paired", NULL };
	static const int mark[3] = { 2, 1, 0 };
	static char out[BT_OUT_MAX];
	struct btdev devs[BT_DEVS_MAX];
	char buf[96];
	int n = 0, more = 0, k, m;

	for (k = 0; k < 3; k++) {
		int rc = btctl(out, sizeof(out), BT_LIST_S, "devices", which[k], NULL, NULL);
		if (rc != 0)
			return reply(c, "err %s", bt_why(out, rc, BT_LIST_S, buf, sizeof(buf)));
		n = bt_devices(out, devs, n, mark[k], &more);
	}
	for (k = 0; k < n; k++) {
		devs[k].order = k;
		devs[k].dbm = -128;
		for (m = 0; m < g.sig->n && m < BT_DEVS_MAX; m++)
			if (!strcmp(g.sig->dev[m].addr, devs[k].addr))
				devs[k].dbm = g.sig->dev[m].dbm;
	}
	qsort(devs, (size_t)n, sizeof(devs[0]), bt_cmp);
	for (k = 0; k < n; k++)
		reply(c, "dev %s %s %s", devs[k].addr,
		      devs[k].connected ? "connected" : devs[k].paired ? "paired" : "seen",
		      devs[k].name[0] ? devs[k].name : "-");
	if (more)
		reply(c, "more %d", more);
	return reply(c, "ok");
}

/* bt scan; as run(). bluetoothd tells a device's signal only while it scans, so it is asked for near the end, from a
 * child of its own. */
static int bt_scan(char *out, size_t n)
{
	static char list[BT_OUT_MAX];
	struct btdev devs[BT_DEVS_MAX];
	struct signals sig = { 0 };
	char secs[8], info[OUT_MAX];
	int rc, nd, more = 0, k, status;
	long end = now_s() + BT_SCAN_S;
	pid_t pid = fork();

	if (pid == 0) {
		sleep(BT_SCAN_S - BT_INFO_S);
		if (btctl(list, sizeof(list), BT_LIST_S, "devices", NULL, NULL, NULL) != 0)
			_exit(1);
		nd = bt_devices(list, devs, 0, 0, &more);
		for (k = 0; k < nd && now_s() < end; k++) {
			if (btctl(info, sizeof(info), 1, "info", devs[k].addr, NULL, NULL) != 0 || !bt_rssi(info))
				continue;
			memcpy(sig.dev[sig.n].addr, devs[k].addr, sizeof(sig.dev[0].addr));
			sig.dev[sig.n++].dbm = bt_rssi(info);
		}
		*g.sig = sig;
		_exit(0);
	}
	snprintf(secs, sizeof(secs), "%d", BT_SCAN_S);
	rc = btctl(out, n, BT_SCAN_S + 5, "--timeout", secs, "scan", "on");
	while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	return rc;
}

/* oqvr-bt set VALUE; 0, or -1 with the reason in why */
static int bt_remember(char *value, char *why, size_t n)
{
	char bin[512], out[OUT_MAX];
	path(bin, sizeof(bin), OQVR_BT_BIN);
	char *a[] = { bin, "set", value, NULL };
	int rc = run(a, out, sizeof(out), RUN_MAX_S);
	const char *s = strstr(out, "OQVR_BT_FAIL ");
	if (rc == 0)
		return 0;
	if (s)
		snprintf(why, n, "%.*s", (int)strcspn(s + 13, "\r\n"), s + 13);
	else
		snprintf(why, n, "it could not be remembered (rc %d)", rc);
	return -1;
}

static int bt_power(struct client *c, char *value)
{
	int on = !strcmp(value, "on"), kept, rc;
	char bin[512], out[OUT_MAX], why[200] = "";
	path(bin, sizeof(bin), SYSTEMCTL_BIN);
	char *ua[] = { bin, "--no-block", on ? "restart" : "stop", BT_UNIT, NULL };

	if (!on) {
		/* Off first: whatever else fails, the radio is what the user asked about */
		rc = run(ua, out, sizeof(out), RUN_MAX_S);
		say("bt off: rc %d", rc);
		if (rc != 0)
			return reply(c, "err systemctl rc %d", rc);
	}
	kept = bt_remember(value, why, sizeof(why)) == 0;
	if (!kept)
		say("bt %s: %s", value, why);
	/* `last` starts it only if it is remembered as on */
	if (set_setting("bluetooth", on && !kept ? "on" : "last") < 0) {
		if (on)
			return reply(c, "err the setting could not be written: %s", strerror(errno));
		return reply(c, "err it goes off, but the setting could not be written: %s", strerror(errno));
	}
	if (!on)
		return kept ? reply(c, "ok stopping") : reply(c, "err it goes off, but %s", why);
	rc = run(ua, out, sizeof(out), RUN_MAX_S);
	say("bt on: rc %d", rc);
	if (rc != 0)
		return reply(c, "err systemctl rc %d", rc);
	return kept ? reply(c, "ok starting") : reply(c, "ok starting, for now only: %s", why);
}

/* What a bt request is: 0 not one, 1 reads or the switch (any time), 2 an action (one at a time) */
static int bt_kind(char **w, int nw)
{
	char addr[18];
	if (nw == 2 && (!strcmp(w[1], "list") || !strcmp(w[1], "on") || !strcmp(w[1], "off")))
		return 1;
	if (nw == 2 && !strcmp(w[1], "scan"))
		return 2;
	return nw == 3 && (!strcmp(w[1], "pair") || !strcmp(w[1], "connect") || !strcmp(w[1], "disconnect") ||
			   !strcmp(w[1], "forget")) && bdaddr(w[2], addr) == 0 ? 2 : 0;
}

/*
 * Whether devices may bond with the headset. Only while a pairing from the menu runs: v_bt switches it off after one,
 * the daemon after a child that something ended and at its own start and end, and bluetoothd by itself a minute later
 * (PairableTimeout in its main.conf) if nothing here runs any more.
 */
static int bt_pairable(const char *value)
{
	char out[512];
	int rc = btctl(out, sizeof(out), BT_STEP_S, "pairable", value, NULL, NULL);
	if (rc != 0)
		say("bt pairable %s: rc %d", value, rc);
	return rc;
}

/* The code in bluetoothctl's last whole "Passkey: 123456" line, whose digits have colours between them (the ones typed
 * so far look different); 0, or -1 without one */
static int bt_code(const char *out, char code[7])
{
	const char *s = NULL, *t = out;
	int n = 0;
	while ((t = strstr(t, "Passkey: ")) != NULL) {
		t += 9;
		if (strchr(t, '\n'))
			s = t;
	}
	for (; s && *s && *s != '\r' && *s != '\n'; s++) {
		if (*s == 27) {
			s += strcspn(s, "m\r\n");
			if (*s != 'm')
				break;
		} else if (*s < '0' || *s > '9' || n == 6) {
			return -1;
		} else {
			code[n++] = *s;
		}
	}
	code[n == 6 ? 6 : 0] = 0;
	return n == 6 ? 0 : -1;
}

static void bt_code_seen(const char *out)
{
	char code[7];
	if (bt_code(out, code) == 0)
		memcpy(g.sig->code, code, sizeof(code));
}

/* The pairing itself; as run(). A keyboard gets a code to type; only a keyboard, since with this agent bluetoothd may
 * ask about any other device a question nobody can answer here. */
static int bt_pair(char *out, size_t n, int max_s, const char *addr, int keyboard)
{
	char bin[512];
	path(bin, sizeof(bin), BTCTL_BIN);
	char *argv[] = { bin, "--agent", keyboard ? "DisplayOnly" : "NoInputNoOutput", "pair", (char *)addr, NULL };
	int rc = run_seen(argv, out, n, max_s, keyboard ? bt_code_seen : NULL);
	explicit_bzero(g.sig->code, sizeof(g.sig->code));
	return rc;
}

/* One bt request (bt_kind says it is one), in a child of its own */
static int v_bt(struct client *c, char **w, int nw)
{
	const char *mode = bt_mode(), *verb = w[1];
	char out[OUT_MAX], addr[18] = "", buf[96];
	int rc = 0, max_s = BT_MAX_S, audio = 0;
	long end = now_s() + max_s;

	if (strcmp(verb, "list") && !g.bt)
		return reply(c, "err the Bluetooth actions are off (--bt)");
	if (!strcmp(verb, "on") || !strcmp(verb, "off"))
		return bt_power(c, w[1]);
	if (strcmp(mode, "full"))
		return reply(c, "err Bluetooth is %s, not in full mode", mode);
	if (!strcmp(verb, "list"))
		return bt_list(c);
	if (nw == 3)
		bdaddr(w[2], addr);
	if (!strcmp(verb, "scan")) {
		max_s = BT_SCAN_S + 5;
		rc = bt_scan(out, sizeof(out));
	} else if (!strcmp(verb, "pair")) {
		int keyboard = btctl(out, sizeof(out), BT_STEP_S, "info", addr, NULL, NULL) == 0 &&
			       strstr(out, "Icon: input-keyboard");
		if (bt_pairable("on") != 0) {
			bt_pairable("off");
			return reply(c, "err Bluetooth can not be made ready for a pairing, try again");
		}
		max_s = keyboard ? BT_KEYS_S : BT_PAIR_S;
		end += max_s - BT_PAIR_S;
		rc = bt_pair(out, sizeof(out), max_s, addr, keyboard);
		if (rc > 0 && strstr(out, "AlreadyExists"))
			rc = 0;
		bt_pairable("off");
		if (rc == 0 && (btctl(out, sizeof(out), BT_STEP_S, "info", addr, NULL, NULL) != 0 || !strstr(out, "Bonded: yes"))) {
			say("bt pair: paired, not bonded");
			return reply(c, "err the device kept no key: forget it here and pair again");
		}
		if (rc == 0) {
			audio = strstr(out, BT_AUDIO_SINK) != NULL;
			/* trusted: it may connect by itself later (headphones switched on again) */
			max_s = BT_STEP_S;
			rc = btctl(out, sizeof(out), max_s, "trust", addr, NULL, NULL);
		}
		/* Some devices connect after a pairing by themselves, others wait for it. Not needed for an ok:
		 * the list shows it, and Connect tries again. */
		int left = (int)(end - now_s());
		if (rc == 0 && left > 0) {
			int crc = btctl(out, sizeof(out), left, "connect", addr, NULL, NULL);
			if (crc != 0)
				say("bt pair: paired, not connected: %s", bt_why(out, crc, left, buf, sizeof(buf)));
		}
	} else if (!strcmp(verb, "forget")) {
		max_s = RUN_MAX_S;
		rc = btctl(out, sizeof(out), max_s, "remove", addr, NULL, NULL);
	} else {
		rc = btctl(out, sizeof(out), max_s, verb, addr, NULL, NULL);
	}
	/* Without the address: the log is kept, and the address is somebody's device */
	say("bt %s: rc %d", verb, rc);
	if (rc == 0) {
		/* Headphones play only with the sound setting for them: the menu says so. Some tell their services
		 * only once connected */
		if (!audio && (!strcmp(verb, "pair") || !strcmp(verb, "connect")) && now_s() < end)
			audio = btctl(out, sizeof(out), BT_STEP_S, "info", addr, NULL, NULL) == 0 && strstr(out, BT_AUDIO_SINK);
		return reply(c, audio ? "ok audio" : "ok");
	}
	const char *why = bt_why(out, rc, max_s, buf, sizeof(buf));
	say("bt %s: %s", verb, why);
	return reply(c, "err %s", why);
}

/* A request handed to a child, which answers it on the client's connection; its pid also in slot, if there is one */
static int child_start(struct client *c, char **w, int nw, int (*fn)(struct client *, char **, int), pid_t *slot)
{
	pid_t pid = fork();
	int k;

	if (pid < 0)
		return reply(c, "err no process: %s", strerror(errno));
	if (pid == 0) {
		/* Not the others' connections: they would stay open while this runs */
		for (k = 0; k < CLIENTS_MAX; k++)
			if (&g.cl[k] != c && g.cl[k].fd >= 0)
				close(g.cl[k].fd);
		close(g.lfd);
		fn(c, w, nw);
		_exit(0);
	}
	c->child = pid;
	if (slot)
		*slot = pid;
	return 0;
}

static int bt_start(struct client *c, char **w, int nw)
{
	int kind = bt_kind(w, nw);

	if (!kind)
		return reply(c, "err usage: bt on|off|list|scan|pair ADDR|connect ADDR|disconnect ADDR|forget ADDR");
	if (kind == 2 && g.bt_child)
		return reply(c, "err busy with another device or a scan, try again in a moment");
	return child_start(c, w, nw, v_bt, kind == 2 ? &g.bt_child : NULL);
}

static int job_start(struct client *c, char **w, int nw, int (*fn)(struct client *, char **, int))
{
	return g.job_child ? reply(c, "err busy with a report or a search, try again in a moment") :
			     child_start(c, w, nw, fn, &g.job_child);
}

static int v_pc(struct client *c, char **w, int nw)
{
	if (nw == 1) {
		pc_line(c);
		return reply(c, "ok");
	}
	if (nw == 2 && !strcmp(w[1], "find"))
		return job_start(c, w, nw, v_pc_find);
	if (nw == 3 && !strcmp(w[1], "set"))
		return pc_set(c, w[2]);
	return reply(c, "err usage: pc | pc set ADDRESS | pc find");
}

/* The mode, a keyboard's code, where the pairings are kept, and why it is off if it failed. */
static void bt_status(struct client *c)
{
	const char *mode = bt_mode();
	char l[512];

	reply(c, "bt mode %s", mode);
	if (g.bt_child && g.sig->code[0])
		reply(c, "bt code %.6s", g.sig->code);
	if (!strcmp(mode, "full") && read_line(BT_KEYS, l, sizeof(l)) == 0 && l[0])
		reply(c, "bt keys %.20s", l);
	if (strcmp(mode, "off"))
		return;
	if (read_line(BT_STATUS, l, sizeof(l)) == 0 && !strncmp(l, "FAIL ", 5))
		reply(c, "bt why %.180s", l + 5);
	else if (read_line(BT_WHY, l, sizeof(l)) == 0 && l[0])
		reply(c, "bt why %.180s", l);
}

/* The wifi lines of the status */
static void wifi_status(struct client *c)
{
	char bin[512], out[OUT_MAX], *save = NULL, *l;
	if (!nm_mode()) {
		wifi_status_wpa(c);
		return;
	}
	path(bin, sizeof(bin), WIFI_BIN);
	char *argv[] = { bin, "status", NULL };
	run(argv, out, sizeof(out), RUN_MAX_S);
	for (l = strtok_r(out, "\n", &save); l; l = strtok_r(NULL, "\n", &save))
		if (!strncmp(l, "wifi ", 5))
			reply(c, "%s", l);
}

static void v_status(struct client *c)
{
	char l[512], bin[512], out[OUT_MAX];
	reply(c, "monitor %s", read_line(STATE_FILE, l, sizeof(l)) == 0 ? l : "none");
	lock_status(c);
	if (here(LOCK_FILE)) {
		reply(c, "ok");
		return;
	}
	path(bin, sizeof(bin), CLIENT_BIN);
	char *ca[] = { bin, "status", NULL };
	run(ca, out, sizeof(out), RUN_MAX_S);
	out[strcspn(out, "\n")] = 0;
	reply(c, "client %s", out[0] ? out : "?");
	path(bin, sizeof(bin), VOL_BIN);
	char *va[] = { bin, "get", NULL };
	run(va, out, sizeof(out), RUN_MAX_S);
	out[strcspn(out, "\n")] = 0;
	reply(c, "vol %s", out[0] ? out : "?");
	reply(c, "sound out %s mic %s", setting("audio", AUDIO_VALUES), setting("mic", MIC_VALUES));
	volume_status(c);
	bt_status(c);
	const char *sl = steamlink_state();
	if (sl)
		reply(c, "steamlink %s", sl);
	if (programs_ready())
		reply(c, "programs ready");
	pc_line(c);
	if (read_line(STREAM_STATE, l, sizeof(l)) == 0)
		reply(c, "stream %s", l);
	reply(c, "rate %s", setting("display_rate", RATE_VALUES));
	if (read_line(VERSION_FILE, l, sizeof(l)) == 0)
		reply(c, "version %.40s", l);
	clock_line(c);
	wifi_status(c);
	update_line(c);
	if (read_line(PACKAGES_STATE, l, sizeof(l)) == 0)
		reply(c, "packages %s", l);
	reply(c, "ok");
}

static void watch_tick(int force_fd)
{
	char l[512];
	int k;
	if (read_line(STATE_FILE, l, sizeof(l)) < 0)
		snprintf(l, sizeof(l), "none");
	int changed = strcmp(l, g.state) != 0;
	if (changed)
		snprintf(g.state, sizeof(g.state), "%s", l);
	for (k = 0; k < CLIENTS_MAX; k++) {
		struct client *c = &g.cl[k];
		if (c->fd >= 0 && c->watch && (changed || c->fd == force_fd))
			reply(c, "state %s", g.state);
	}
}

static void menu_push(int force_fd)
{
	int k;
	for (k = 0; k < CLIENTS_MAX; k++) {
		struct client *c = &g.cl[k];
		if (c->fd >= 0 && c->watch && (force_fd < 0 || c->fd == force_fd))
			reply(c, "menu %s", g.menu_open ? "open" : "closed");
	}
}

/* The lock: a change goes to every watcher, and the menu closes when it comes on. To force_fd at once, if there is one. */
static void lock_tick(int force_fd)
{
	int k, on = here(LOCK_FILE), changed = on != g.locked;

	if (changed) {
		g.locked = on;
		say("lock %s", on ? "on" : "off");
		if (on)
			menu_close("locked");
	}
	mute_tick(changed);
	if (!changed && (force_fd < 0 || !here(LOCK_PIN)))
		return;
	for (k = 0; k < CLIENTS_MAX; k++) {
		struct client *c = &g.cl[k];
		if (c->fd >= 0 && c->watch && (changed || c->fd == force_fd))
			reply(c, "lock %s", on ? "on" : "off");
	}
}

static long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000;
}

/* Once a second: the volume keys' devices that are not open, by their names in the kernel's list */
static void keys_open(void)
{
	char p[512], l[512], *e;
	int k, n, cur = -1, missing = 0;
	FILE *f;

	for (k = 0; k < KEY_DEVS_N; k++)
		missing |= g.key_fd[k] < 0;
	path(p, sizeof(p), INPUT_LIST);
	if (!missing || !(f = fopen(p, "re")))
		return;
	while (fgets(l, sizeof(l), f)) {
		if (!strncmp(l, "N: Name=\"", 9)) {
			l[strcspn(l, "\n")] = 0;
			for (cur = -1, k = 0; k < KEY_DEVS_N; k++) {
				size_t len = strlen(KEY_DEVS[k]);
				if (!strncmp(l + 9, KEY_DEVS[k], len) && !strcmp(l + 9 + len, "\""))
					cur = k;
			}
		} else if (cur >= 0 && g.key_fd[cur] < 0 && !strncmp(l, "H: Handlers=", 12) &&
			   (e = strstr(l, "event")) && sscanf(e, "event%d", &n) == 1) {
			char dev[64];
			snprintf(dev, sizeof(dev), INPUT_DIR "/event%d", n);
			path(p, sizeof(p), dev);
			g.key_fd[cur] = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
			if (g.key_fd[cur] >= 0)
				say("volume key: %s (%s)", dev, KEY_DEVS[cur]);
		}
	}
	fclose(f);
}

static void keys_read(int k)
{
	struct input_event ev[16];
	ssize_t n;
	size_t i;

	while ((n = read(g.key_fd[k], ev, sizeof(ev))) > 0) {
		for (i = 0; i < (size_t)n / sizeof(ev[0]); i++) {
			int dir = ev[i].code == KEY_VOLUMEUP ? 1 : ev[i].code == KEY_VOLUMEDOWN ? -1 : 0;
			if (ev[i].type == EV_SYN && ev[i].code == SYN_DROPPED)
				g.key_held = 0; /* its release may be lost */
			if (ev[i].type != EV_KEY || !dir)
				continue;
			if (ev[i].value == 1) {
				g.key_steps += dir;
				g.key_held = dir;
				g.key_next = now_ms() + KEY_HOLD_MS;
				g.key_said[0] = 0;
			} else if (ev[i].value == 0 && g.key_held == dir) {
				g.key_held = 0;
			}
		}
	}
	if (n < 0 && (errno == EAGAIN || errno == EINTR))
		return;
	close(g.key_fd[k]); /* gone: looked for again */
	g.key_fd[k] = -1;
	g.key_held = 0;
}

/* The volume keys, one step at a time. Before lock_tick: what was pressed while a PIN was tried is dropped. */
static void keys_tick(void)
{
	char bin[512], out[sizeof(g.key_said)];
	char *argv[] = { bin, NULL, NULL };
	int k, rc;

	for (k = 0; k < KEY_DEVS_N; k++)
		if (g.key_fd[k] >= 0)
			keys_read(k);
	if (g.locked || here(LOCK_FILE) || here(ASLEEP))
		g.key_steps = g.key_held = 0;
	if (!g.key_steps && g.key_held && now_ms() >= g.key_next)
		g.key_steps = g.key_held;
	if (!g.key_steps)
		return;
	argv[1] = g.key_steps > 0 ? "up" : "down";
	g.key_steps += g.key_steps > 0 ? -1 : 1;
	path(bin, sizeof(bin), VOL_BIN);
	rc = run(argv, out, sizeof(out), RUN_MAX_S);
	out[strcspn(out, "\n")] = 0;
	/* At the end of the range, or not possible: a key that stays down does not go on */
	if (rc != 0 || !strcmp(out, g.key_said))
		g.key_held = 0;
	else
		say("volume key %s: %s", argv[1], out);
	if (rc != 0)
		say("volume key %s: rc %d %s", argv[1], rc, out);
	snprintf(g.key_said, sizeof(g.key_said), "%s", out);
	if (g.key_next < now_ms() + KEY_EVERY_MS)
		g.key_next = now_ms() + KEY_EVERY_MS;
}

/* How long the main loop may wait, in ms */
static int keys_wait(void)
{
	long left = g.key_next - now_ms();
	return g.key_steps ? 0 : !g.key_held || left > 250 ? 250 : left > 0 ? (int)left : 0;
}

/* Once a second: the menu opened for a stream that waits for video, once per wait. */
static void stream_tick(void)
{
	char l[80];
	if (read_line(STREAM_STATE, l, sizeof(l)) < 0 || strncmp(l, "waiting", 7)) {
		g.waiting_since = 0;
		g.waiting_told = 0;
		return;
	}
	if (!g.waiting_since)
		g.waiting_since = now_s();
	if (g.waiting_told || now_s() - g.waiting_since < STREAM_WAIT_S)
		return;
	g.waiting_told = 1;
	if (!g.menu_open && !g.locked) {
		g.menu_open = 1;
		say("system menu open (the stream waits for video)");
		menu_push(-1);
	}
}

/* The question to the watchers: to force_fd at once if one is to be seen, to all when that changed (always: a new one). */
static void card_tick(int force_fd, int always)
{
	int k, out = g.card_id && (!strcmp(g.card_state, "waiting") || !strcmp(g.card_state, "shown")) &&
		     !here(LOCK_FILE) && !here(ASLEEP);
	int changed = always || out != g.card_out;

	g.card_out = out;
	for (k = 0; k < CLIENTS_MAX; k++) {
		struct client *c = &g.cl[k];
		if (c->fd < 0 || !c->watch || !(changed || (out && c->fd == force_fd)))
			continue;
		if (out)
			reply(c, "card %lu %s", g.card_id, g.card_hex);
		else
			reply(c, "card none");
	}
}

/* 1 to CARD_TEXT_MAX characters of printable ASCII in hex */
static int is_card_text(const char *s)
{
	size_t n = strlen(s), i;

	if (!n || n % 2 || n > 2 * CARD_TEXT_MAX)
		return 0;
	for (i = 0; i < n; i += 2) {
		int h = hexval(s[i]), l = hexval(s[i + 1]);
		if (h < 0 || l < 0 || h * 16 + l < 0x20 || h * 16 + l > 0x7e)
			return 0;
	}
	return 1;
}

static int v_card(struct client *c, char **w, int nw)
{
	static const char *const ANSWERS[] = { "ok", "problem", "repeat", "stop", NULL };
	char l[16];
	int k;

	if (read_line(CARDS_ON, l, sizeof(l)) < 0 || strcmp(l, "on"))
		return reply(c, "err card: not a test launch");
	if (nw == 1) {
		if (g.card_id)
			reply(c, "card %lu %s %ld", g.card_id, g.card_state, (long)(now_s() - g.card_at));
		else
			reply(c, "card none");
		return reply(c, "ok");
	}
	if (nw < 3 || !is_uint(w[2], 9) || !strtoul(w[2], NULL, 10))
		return reply(c, "err card: usage: card [put ID HEX | shown ID | answer ID WORD]");
	unsigned long id = strtoul(w[2], NULL, 10);
	if (nw == 4 && !strcmp(w[1], "put")) {
		if (!is_card_text(w[3]))
			return reply(c, "err card: a text is 1 to %d characters of printable ASCII in hex", CARD_TEXT_MAX);
		if (here(ASLEEP))
			return reply(c, "err card: the headset sleeps");
		g.card_id = id;
		snprintf(g.card_hex, sizeof(g.card_hex), "%s", w[3]);
		g.card_state = "waiting";
		g.card_at = now_s();
		say("card %lu: %zu characters", id, strlen(w[3]) / 2);
		card_tick(-1, 1);
		return reply(c, "ok card %lu", id);
	}
	if (id != g.card_id || (strcmp(g.card_state, "waiting") && strcmp(g.card_state, "shown")))
		return reply(c, "err card: %lu does not wait for an answer", id);
	if (nw == 3 && !strcmp(w[1], "shown")) {
		if (!strcmp(g.card_state, "waiting")) {
			g.card_state = "shown";
			g.card_at = now_s();
			say("card %lu: shown", id);
		}
		return reply(c, "ok card %lu", id);
	}
	for (k = 0; nw == 4 && !strcmp(w[1], "answer") && ANSWERS[k]; k++) {
		if (strcmp(w[3], ANSWERS[k]))
			continue;
		g.card_state = ANSWERS[k];
		g.card_at = now_s();
		say("card %lu: %s", id, g.card_state);
		card_tick(-1, 0);
		return reply(c, "ok card %lu", id);
	}
	return reply(c, "err card: usage: card [put ID HEX | shown ID | answer ID WORD]");
}

static int v_menu(struct client *c, char **w, int nw)
{
	int open;
	if (nw == 1)
		return reply(c, "menu %s", g.menu_open ? "open" : "closed"), reply(c, "ok");
	if (nw != 2)
		return reply(c, "err usage: menu [open|close|toggle]");
	if (!strcmp(w[1], "open"))
		open = 1;
	else if (!strcmp(w[1], "close"))
		open = 0;
	else if (!strcmp(w[1], "toggle"))
		open = !g.menu_open;
	else
		return reply(c, "err usage: menu [open|close|toggle]");
	if (open != g.menu_open) {
		g.menu_open = open;
		say("system menu %s", open ? "open" : "closed");
		menu_push(-1);
	}
	return reply(c, "ok menu %s", g.menu_open ? "open" : "closed");
}

static int handle(struct client *c, char *line)
{
	char *w[7];
	int nw = 0;
	size_t i, n = strlen(line);

	/* printable ASCII words, single spaces */
	for (i = 0; i < n; i++)
		if ((unsigned char)line[i] < 0x20 || (unsigned char)line[i] > 0x7e)
			return reply(c, "err a request is printable ASCII");
	if (n == 0 || line[0] == ' ' || line[n - 1] == ' ' || strstr(line, "  "))
		return reply(c, "err words separated by single spaces");
	for (char *s = line;;) {
		if (nw == 7)
			return reply(c, "err too many words");
		w[nw++] = s;
		s = strchr(s, ' ');
		if (!s)
			break;
		*s++ = 0;
	}
	/* not a tester's wait for an answer, once a second */
	if ((strcmp(w[0], "wifi") || nw < 2 || strcmp(w[1], "connect")) && (strcmp(w[0], "card") || nw > 1))
		say("request: %s%s%s", w[0], nw > 1 ? " " : "", nw > 1 ? w[1] : "");

	if (here(LOCK_FILE) && strcmp(w[0], "status") && !lock_lets(w))
		return reply(c, "err locked");
	if (!strcmp(w[0], "ping") && nw == 1)
		reply(c, "ok oqvr-menud 1");
	else if (!strcmp(w[0], "help") && nw == 1) {
		reply(c, "verbs ping help status warn watch menu vol sound app pc rate report sleep return lock usb wifi bt update card");
		reply(c, "ok");
	} else if (!strcmp(w[0], "status") && nw == 1)
		v_status(c);
	else if (!strcmp(w[0], "warn") && nw == 1) {
		char l[512];
		reply(c, "monitor %s", read_line(STATE_FILE, l, sizeof(l)) == 0 ? l : "none");
		reply(c, "ok");
	} else if (!strcmp(w[0], "watch") && nw == 1) {
		c->watch = 1;
		reply(c, "ok watching");
		watch_tick(c->fd);
		menu_push(c->fd);
		lock_tick(c->fd);
		card_tick(c->fd, 0);
	} else if (!strcmp(w[0], "lock"))
		v_lock(c, w, nw);
	else if (!strcmp(w[0], "usb"))
		v_usb(c, w, nw);
	else if (!strcmp(w[0], "menu"))
		v_menu(c, w, nw);
	else if (!strcmp(w[0], "card"))
		v_card(c, w, nw);
	else if (!strcmp(w[0], "vol"))
		v_vol(c, w, nw);
	else if (!strcmp(w[0], "sound"))
		v_sound(c, w, nw);
	else if (!strcmp(w[0], "app"))
		v_app(c, w, nw);
	else if (!strcmp(w[0], "pc"))
		v_pc(c, w, nw);
	else if (!strcmp(w[0], "rate"))
		v_rate(c, w, nw);
	else if (!strcmp(w[0], "report") && nw == 1)
		job_start(c, w, nw, v_report);
	else if (!strcmp(w[0], "sleep") && nw == 1)
		v_sleep(c);
	else if (!strcmp(w[0], "return") && nw == 1)
		v_return(c);
	else if (!strcmp(w[0], "return") && nw == 2 && !strcmp(w[1], "android"))
		v_return_android(c);
	else if (!strcmp(w[0], "wifi"))
		v_wifi(c, w, nw);
	else if (!strcmp(w[0], "bt"))
		bt_start(c, w, nw);
	else if (!strcmp(w[0], "update"))
		v_update(c, w, nw);
	else
		reply(c, "err unknown request");
	return 0;
}

/* The whole lines received so far, up to one that a child answers */
static void take_lines(struct client *c)
{
	while (!c->child) {
		char *nl = memchr(c->buf, '\n', c->len);
		if (!nl)
			break;
		*nl = 0;
		size_t used = (size_t)(nl - c->buf) + 1;
		if (nl > c->buf && nl[-1] == '\r')
			nl[-1] = 0;
		handle(c, c->buf);
		if (c->fd < 0)
			break;
		memmove(c->buf, c->buf + used, c->len - used);
		wipe(c->buf + c->len - used, used);
		c->len -= used;
	}
	if (c->fd >= 0 && !c->child && c->len == sizeof(c->buf)) {
		reply(c, "err line too long");
		close(c->fd);
		c->fd = -1;
	}
	if (c->fd < 0) {
		wipe(c->buf, sizeof(c->buf));
		c->len = 0;
	}
}

static void on_readable(struct client *c)
{
	ssize_t n = recv(c->fd, c->buf + c->len, sizeof(c->buf) - c->len, 0);
	if (n < 0 && (errno == EINTR || errno == EAGAIN))
		return;
	if (n <= 0) {
		close(c->fd);
		c->fd = -1;
		wipe(c->buf, sizeof(c->buf));
		c->len = 0;
		return;
	}
	c->len += (size_t)n;
	take_lines(c);
}

/* Pairing off again where no child did it: one was ended, or this daemon starts (after a crash) or ends */
static void bt_left(int always)
{
	if (g.bt && !strcmp(bt_mode(), "full") && (always || g.bt_child))
		bt_pairable("off");
}

/* The children that ended, and what their clients sent meanwhile */
static void reap(void)
{
	int k, status;
	for (k = 0; k < CLIENTS_MAX; k++) {
		struct client *c = &g.cl[k];
		if (!c->child || waitpid(c->child, &status, WNOHANG) != c->child)
			continue;
		if (g.bt_child == c->child) {
			g.bt_child = 0;
			explicit_bzero(g.sig->code, sizeof(g.sig->code));
		}
		if (g.job_child == c->child)
			g.job_child = 0;
		if (g.wifi_child == c->child)
			g.wifi_child = 0;
		c->child = 0;
		/* The child has answered, unless something ended it */
		if (!WIFEXITED(status)) {
			reply(c, "err the request was ended");
			bt_left(1);
		}
		if (c->fd >= 0)
			take_lines(c);
	}
}
/* --- setup -------------------------------------------------------------------------------------------------- */

static int mkdirs(const char *p, mode_t mode)
{
	char b[512];
	snprintf(b, sizeof(b), "%s", p);
	for (char *s = b + 1; *s; s++) {
		if (*s != '/')
			continue;
		*s = 0;
		if (mkdir(b, 0755) < 0 && errno != EEXIST)
			return -1;
		*s = '/';
	}
	if (mkdir(b, mode) < 0 && errno != EEXIST)
		return -1;
	return chmod(b, mode);
}

static int listen_sock(void)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	struct stat st;
	char dir[512];
	int fd;

	if (strlen(g.sock) >= sizeof(a.sun_path))
		return say("socket path too long"), -1;
	snprintf(dir, sizeof(dir), "%s", g.sock);
	*strrchr(dir, '/') = 0;
	if (mkdirs(dir, 0700) < 0)
		return say("socket directory %s: %s", dir, strerror(errno)), -1;
	if (lstat(g.sock, &st) == 0) {
		if (!S_ISSOCK(st.st_mode))
			return say("%s exists and is not a socket", g.sock), -1;
		unlink(g.sock);
	}
	strcpy(a.sun_path, g.sock);
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0 || chmod(g.sock, 0600) < 0 || listen(fd, 4) < 0)
		return say("socket %s: %s", g.sock, strerror(errno)), -1;
	return fd;
}

static void on_accept(int lfd)
{
	struct ucred cr;
	socklen_t l = sizeof(cr);
	/* blocking (it is read only after poll says so); a client that stops reading is dropped after 2 s */
	struct timeval tv = { .tv_sec = 2 };
	int fd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC), k;
	if (fd < 0)
		return;
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &l) < 0 || cr.uid != geteuid()) {
		say("client of uid %d refused", (int)cr.uid);
		close(fd);
		return;
	}
	for (k = 0; k < CLIENTS_MAX && g.cl[k].fd >= 0; k++)
		;
	if (k == CLIENTS_MAX) {
		static const char m[] = "err too many clients\n";
		if (send(fd, m, sizeof(m) - 1, MSG_NOSIGNAL) < 0) {
			/* closed anyway */
		}
		close(fd);
		return;
	}
	g.cl[k].fd = fd;
	g.cl[k].watch = 0;
	g.cl[k].child = 0;
	g.cl[k].len = 0;
}

static int selftest(void)
{
	int bad = 0;
	char s[80];
#define T(x) do { if (!(x)) { fprintf(stderr, "selftest: %s\n", #x); bad = 1; } } while (0)
	T(is_db("0") && is_db("-3") && is_db("-60") && is_db("-99") && is_db("-0.75") && is_db("-14.25") && is_db("-9.5"));
	T(!is_db("-14.") && !is_db("-14.3") && !is_db("-014.25") && !is_db("-100.5") && !is_db("-.5") && !is_db("-14.25 "));
	T(!is_db("") && !is_db("3") && !is_db("-0") && !is_db("-100") && !is_db("-3;") && !is_db("--3"));
	T(is_pc("192.168.1.20") && is_pc("10.0.0.1") && is_pc("172.31.9.254") && is_pc("10.42.1.7"));
	T(!is_pc("") && !is_pc("10.42.0.7") && !is_pc("8.8.8.8") && !is_pc("172.32.0.1") && !is_pc("127.0.0.1"));
	T(!is_pc("192.168.1.0") && !is_pc("192.168.1.255") && !is_pc("192.168.1") && !is_pc("192.168.1.2.3"));
	T(!is_pc("192.168.01.2") && !is_pc("192.168.1.256") && !is_pc("192.168.1.1000") && !is_pc("192.168.1.2;") &&
	  !is_pc("192..1.2") && !is_pc("pc"));
	{
		int off = 1;
		T(zone_offset("39600", 100, &off) == 0 && off == 39600);
		T(zone_offset("39600 200 36000", 199, &off) == 0 && off == 39600);
		T(zone_offset("39600 200 36000", 200, &off) == 0 && off == 36000);
		T(zone_offset("-12600", 0, &off) == 0 && off == -12600);
		T(zone_offset("", 0, &off) < 0 && zone_offset("x", 0, &off) < 0 && zone_offset("39600 200", 0, &off) < 0 &&
		  zone_offset("99999", 0, &off) < 0);
	}
	T(is_card_text("41") && is_card_text("7e20") && !is_card_text("") && !is_card_text("4") && !is_card_text("0a") &&
	  !is_card_text("7f") && !is_card_text("4g"));
	ssid_text_to_hex("a\\x20b\\\\", s, sizeof(s));
	T(!strcmp(s, "6120625c"));
	T(is_uint("12", 6) && !is_uint("1a", 6) && !is_uint("", 6) && !is_uint("1234567", 6));
	volume_line("state done; keys wiped\nvolume read-write qkx-vol, 6144 groups\n", s, sizeof(s));
	T(!strcmp(s, "read-write qkx-vol, 6144 groups"));
	volume_line("state done\nvolume none", s, sizeof(s));
	T(!strcmp(s, "none"));
	volume_line("state done\nvolumes 2\n", s, sizeof(s));
	T(!s[0]);
	mount_point("/dev/root / ext4 rw 0 0\n" VOL_DEV " /vol ext4 rw 0 0\n", VOL_DEV, s, sizeof(s));
	T(!strcmp(s, "/vol"));
	mount_point(VOL_DEV "c /x ext4 rw 0 0\n", VOL_DEV, s, sizeof(s));
	T(!s[0]);
	{
		char a[18], l[160];
		const char *fl;
		struct btdev d[BT_DEVS_MAX];
		int n, more = 0;
		T(bdaddr("aa:BB:0c:dd:ee:ff", a) == 0 && !strcmp(a, "AA:BB:0C:DD:EE:FF"));
		T(bdaddr("AA:BB:CC:DD:EE:F", a) < 0 && bdaddr("AA:BB:CC:DD:EE:FF0", a) < 0 && bdaddr("AA-BB-CC-DD-EE-FF", a) < 0);
		T(bdaddr("AA:BB:CC:DD:EE:FG", a) < 0 && bdaddr("AA:BB:CC:DD:EE:FF x", a) == 0);
		snprintf(l, sizeof(l), "Device AA:BB:CC:DD:EE:01 Head phones\n[CHG] Device AA:BB:CC:DD:EE:02 RSSI: -60\n"
			 "\r\x1b[KDevice aa:bb:cc:dd:ee:03 \x01x\nDevice AA:BB:CC:DD:EE:0 short\n");
		n = bt_devices(l, d, 0, 0, &more);
		T(n == 2 && !strcmp(d[0].name, "Head phones") && !strcmp(d[1].addr, "AA:BB:CC:DD:EE:03") &&
		  !strcmp(d[1].name, "?x") && !d[0].paired);
		snprintf(l, sizeof(l), "Device AA:BB:CC:DD:EE:03 x\nDevice AA:BB:CC:DD:EE:04 New\n");
		n = bt_devices(l, d, n, 2, &more);
		T(n == 3 && d[1].connected && !d[0].connected && d[2].connected && !strcmp(d[2].name, "New"));
		T(bt_rssi("\tName: x\n\tRSSI: 0xffffffc4 (-60)\n\tTxPower: 0x4 (4)\n") == -60 && bt_rssi("RSSI: -71\r\n") == -71 &&
		  !bt_rssi("RSSI: 0x0 (0)") && !bt_rssi("Name: a-b"));
		char code[7];
		T(bt_code("[agent] Passkey: \033[1;30m\033[1;37m000042\n\033[0m", code) == 0 && !strcmp(code, "000042"));
		T(bt_code("Passkey: 111111\nPasskey: \033[1;30m12\033[1;37m3456\n", code) == 0 && !strcmp(code, "123456"));
		T(bt_code("Passkey: 111111\nPasskey: 12", code) == 0 && !strcmp(code, "111111"));
		T(bt_code("Passkey: 1234", code) < 0 && bt_code("Passkey: 12345x\n", code) < 0 && bt_code("", code) < 0);
		snprintf(l, sizeof(l), "network id / ssid / bssid / flags");
		T(saved_line(l, s, sizeof(s), &fl) < 0);
		snprintf(l, sizeof(l), "3\thome\\x20net\tany\t[CURRENT]");
		T(saved_line(l, s, sizeof(s), &fl) == 3 && !strcmp(s, "686f6d65206e6574") && !strcmp(fl, "[CURRENT]"));
		snprintf(l, sizeof(l), "0\tab\tany\t");
		T(saved_line(l, s, sizeof(s), &fl) == 0 && !strcmp(s, "6162") && !strcmp(fl, "-"));
	}
#undef T
	puts(bad ? "selftest FAILED" : "selftest ok");
	return bad;
}

/* `ask`: one of a few fixed requests to the running daemon, or a card, its answer on stdout up to the "ok" or "err" line.
 * 0 for ok, 1 for err or no whole answer within ASK_MAX_S, 2 for another request. */
#define ASK_MAX_S 20

static int ask(int n, char **w)
{
	static const char *const verbs[] = { "status", "menu open", "menu close", "card" };
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	char line[LINE_MAX_B], buf[4096], p[300];
	size_t len = 0, k;
	time_t t0 = time(NULL);
	int fd, rc = -1;

	snprintf(line, sizeof(line), "%s%s%s", n > 0 ? w[0] : "", n > 1 ? " " : "", n > 1 ? w[1] : "");
	for (k = 0; k < sizeof(verbs) / sizeof(verbs[0]); k++)
		if (n <= 2 && !strcmp(line, verbs[k]))
			break;
	if (n == 4 && !strcmp(line, "card put") && is_uint(w[2], 9) && is_card_text(w[3]))
		snprintf(line, sizeof(line), "card put %s %s", w[2], w[3]);
	else if (k == sizeof(verbs) / sizeof(verbs[0])) {
		fprintf(stderr, "usage: oqvr-menud ask status | menu open | menu close | card | card put ID HEX\n");
		return 2;
	}
	path(p, sizeof(p), SOCK_PATH);
	if (strlen(p) >= sizeof(a.sun_path)) {
		fprintf(stderr, "oqvr-menud: %s: the path is too long\n", p);
		return 1;
	}
	strcpy(a.sun_path, p);
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	signal(SIGPIPE, SIG_IGN);
	if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof(a)) < 0 || dprintf(fd, "%s\n", line) < 0) {
		fprintf(stderr, "oqvr-menud: %s: %s\n", a.sun_path, strerror(errno));
		return 1;
	}
	while (rc < 0 && time(NULL) - t0 < ASK_MAX_S) {
		struct pollfd pf = { .fd = fd, .events = POLLIN };
		char *nl;
		ssize_t r;

		if (poll(&pf, 1, 1000) <= 0)
			continue;
		r = read(fd, buf + len, sizeof(buf) - 1 - len);
		if (r <= 0)
			break;
		len += r;
		buf[len] = 0;
		while (rc < 0 && (nl = strchr(buf, '\n'))) {
			*nl = 0;
			puts(buf);
			if (!strcmp(buf, "ok") || !strncmp(buf, "ok ", 3))
				rc = 0;
			else if (!strncmp(buf, "err ", 4))
				rc = 1;
			len -= nl + 1 - buf;
			memmove(buf, nl + 1, len + 1);
		}
		if (len == sizeof(buf) - 1)
			break;	/* no answer has a line this long */
	}
	if (rc < 0)
		fprintf(stderr, "oqvr-menud: no whole answer after %ld s\n", (long)(time(NULL) - t0));
	close(fd);
	return rc < 0 ? 1 : rc;
}

int main(int argc, char **argv)
{
	const char *sock = NULL, *tr = getenv("OQVR_TEST_ROOT");
	struct sigaction sa = { .sa_handler = on_signal };
	time_t t_start = time(NULL), last_tick = 0;
	int lfd, k;

	const int asks = argc > 1 && !strcmp(argv[1], "ask");

	for (k = 1; !asks && k < argc; k++) {
		const char *a = argv[k], *v = k + 1 < argc ? argv[k + 1] : NULL;
		if (!strcmp(a, "--selftest"))
			return selftest();
		else if (!strcmp(a, "--bt"))
			g.bt = 1;
		else if (!strcmp(a, "--socket") && v)
			sock = v, k++;
		else if (!strcmp(a, "--log") && v)
			g.log_path = v, k++;
		else if (!strcmp(a, "--seconds") && v && is_uint(v, 6))
			g.seconds = atol(v), k++;
		else {
			fprintf(stderr, "usage: oqvr-menud [--socket PATH] [--log PATH] [--bt] [--seconds N] | ask status|menu open|menu close|card|card put ID HEX | --selftest\n");
			return 2;
		}
	}
	if (tr && *tr) {
		char m[300];
		struct stat st;
		snprintf(m, sizeof(m), "%s/OQVR_TEST_ROOT", tr);
		if (tr[0] != '/' || strlen(tr) >= sizeof(g.root) || stat(m, &st) < 0) {
			fprintf(stderr, "oqvr-menud: bad OQVR_TEST_ROOT\n");
			return 2;
		}
		snprintf(g.root, sizeof(g.root), "%s", tr);
		/* the test root reaches the programs this one runs (they use it the same way) */
		snprintf(g.test_env, sizeof(g.test_env), "OQVR_TEST_ROOT=%s", tr);
		ENV[2] = g.test_env;
	}
	if (asks)
		return ask(argc - 2, argv + 2);
	if (sock)
		snprintf(g.sock, sizeof(g.sock), "%s", sock);
	else
		path(g.sock, sizeof(g.sock), SOCK_PATH);
	umask(077);
	if (g.log_path) {
		g.log_fd = open(g.log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
		if (g.log_fd < 0) {
			fprintf(stderr, "oqvr-menud: log %s: %s\n", g.log_path, strerror(errno));
			return 1;
		}
	}
	for (k = 0; k < CLIENTS_MAX; k++)
		g.cl[k].fd = -1;
	for (k = 0; k < KEY_DEVS_N; k++)
		g.key_fd[k] = -1;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	signal(SIGHUP, SIG_IGN);
	sa.sa_handler = on_child;
	sigaction(SIGCHLD, &sa, NULL);
	g.sig = mmap(NULL, sizeof(*g.sig), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (g.sig == MAP_FAILED)
		return say("no memory"), 1;
	bt_left(1);
	lfd = listen_sock();
	if (lfd < 0)
		return 1;
	g.lfd = lfd;
	say("listening on %s; Bluetooth actions %s", g.sock, g.bt ? "on" : "off");
	while (!g_stop) {
		struct pollfd pf[CLIENTS_MAX + 1 + KEY_DEVS_N];
		int idx[CLIENTS_MAX + 1], n = 0, keys = 0;
		time_t now = time(NULL);

		if (g.seconds && now - t_start >= g.seconds)
			break;
		reap();
		keys_tick();
		lock_tick(-1);
		card_tick(-1, 0);
		if (now != last_tick) {
			last_tick = now;
			watch_tick(-1);
			stream_tick();
			keys_open();
			if (!g.job_child)
				report_clean(); /* of one that was killed, or cut by the power */
		}
		pf[n].fd = lfd;
		pf[n].events = POLLIN;
		idx[n++] = -1;
		for (k = 0; k < CLIENTS_MAX; k++)
			if (g.cl[k].fd >= 0 && !g.cl[k].child) {
				pf[n].fd = g.cl[k].fd;
				pf[n].events = POLLIN;
				idx[n++] = k;
			}
		for (k = 0; k < KEY_DEVS_N; k++)
			if (g.key_fd[k] >= 0) {
				pf[n + keys].fd = g.key_fd[k]; /* read by keys_tick */
				pf[n + keys++].events = POLLIN;
			}
		int r = poll(pf, (nfds_t)(n + keys), keys_wait());
		if (r <= 0)
			continue;
		for (k = 0; k < n; k++) {
			if (!(pf[k].revents & (POLLIN | POLLHUP | POLLERR)))
				continue;
			if (idx[k] < 0)
				on_accept(lfd);
			else if (g.cl[idx[k]].fd >= 0)
				on_readable(&g.cl[idx[k]]);
		}
	}
	for (k = 0; k < CLIENTS_MAX; k++)
		if (g.cl[k].fd >= 0)
			close(g.cl[k].fd);
	close(lfd);
	unlink(g.sock);
	bt_left(0);
	say("exit");
	return 0;
}
