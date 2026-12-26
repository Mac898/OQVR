<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# oqvr-update

Checks whether a newer release exists, for the system menu's **Updates** page. It never downloads or installs anything:
the user installs the new app from a PC ([user guide](../../docs/user-guide.md#updates)).

**Only when asked.** The menu's "Check now" makes the menu daemon write `/tmp/oqvr/update-request`, and a systemd path
unit starts one check. Opening the page sends nothing.

**What it sends.** One HTTPS request to `github.com` for the project's public list of releases, with no serial number,
device name or version. GitHub sees the headset's IP address, as for any web page. Redirects are not followed.

**What it can do.** It runs as a temporary user without privileges or devices, and sees none of root's files. A forged
answer could at worst show a release that does not exist or hide one; Android only accepts an update signed with the
app's own key.

| File | What |
|---|---|
| `oqvr-update-check` | the check; its header describes the answer, the errors and how versions compare |
| `oqvr-update-check.path`, `oqvr-update-check.service` | the trigger and the sandbox |

The answer is one line in `/run/oqvr-update/state`. The headset's clock is wrong until a time server has answered, and
certificates cannot be checked before that, so an early check waits up to 18 s and then reports `why=clock`.

The running version comes from the recipe's `OQVR_RELEASE_VERSION`. It defaults to the series alone (such as `0.6`), so
that only a newer series counts as an update. A build you publish should set the exact version, for example
`OQVR_RELEASE_VERSION = "0.6.0-pre12"`.
