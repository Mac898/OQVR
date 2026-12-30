<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# oqvr-update

Checks whether a newer release of the system exists, for the system menu's **Updates** page. It never downloads or installs
anything: the user installs the new app from a PC ([user guide](../../docs/user-guide.md#updates)). The programs' updates are
[separate](../../rootfs/README.md#programs-as-packages).

**Only when asked.** Opening the page, or its "Check again", makes the menu daemon write `/tmp/oqvr/update-request`, and a
systemd path unit starts one check. The programs' feed is asked at the same time.

**What it sends.** One HTTPS request to `github.com` for the project's public list of releases, with no serial number,
device name or version. GitHub sees the headset's IP address, as for any web page. Redirects are not followed. The programs'
feed gets requests for its package list and changelogs, and for the packages you update.

**What it can do.** It runs as a temporary user without privileges or devices, and sees none of root's files. A forged
answer could at worst show a release that does not exist or hide one; Android only accepts an update signed with the
app's own key.

| File | What |
|---|---|
| `oqvr-update-check` | the check; its header describes the answer, the errors and how versions compare |
| `oqvr-update-check.path`, `oqvr-update-check.service` | the trigger and the sandbox |

The answer is one line in `/run/oqvr-update/state`. The headset's clock is wrong until a time server has answered, and
certificates cannot be checked before that, so an early check waits up to 18 s and then reports `why=clock`.

The running version comes from `OQVR_RELEASE_VERSION`, set in `meta-oqvr/conf/distro/oqvr.conf` and raised with each release.
With the series alone (such as `0.6`) only a newer series counts as an update: 0.6.0 was built so and does not show 0.6.1.
