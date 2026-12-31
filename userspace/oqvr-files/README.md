# oqvr-files/

One folder of the headset in the PC's own file manager, over the USB cable: to copy apps, pictures and other files in and
out. It uses MTP, as phones do, so both sides can use the files at the same time. The MTP program is
[uMTP-Responder](https://github.com/viveris/uMTP-Responder) 2.0.0; `oqvr-files` runs it with no rights but the folder's.

**It has not run on a headset yet.** It is off until you turn on **Connect to PC** in the system menu (System). The menu has
the switch only when the read-write volume is in use.

| PC | What it needs |
|---|---|
| Linux | nothing: the file managers of GNOME and KDE show it (tested with libmtp, the library they use) |
| Windows | nothing: Windows has the driver, and the headset names it. Not tested yet |
| macOS | a program for MTP. The Finder has none |

Licence: GPL-3.0-or-later, uMTP-Responder's too.

## The switch

It ends by itself 10 seconds after the cable is out, at the lock, and after an hour without use. It is off again after each start
of the headset. While it is on, the headset does not go to sleep because it is off the head. The power key still puts it to
sleep. A PC that sleeps does not end it, unless it cuts the power of its USB port, which looks like a pulled cable.

The menu starts `oqvr-usb.service`, which runs this:

```sh
oqvr-usb-gadget --files "/usr/libexec/oqvr-usb/oqvr-files --locked FILE --cable FILE /home/shared"
```

[`oqvr-usb-gadget`](../oqvr-usb/oqvr-usb-gadget) adds the folder to the USB gadget beside the network link, and beside the
installer's interface if a program for that follows. It puts the gadget back afterwards. Each time the network link drops
for a moment. The kernel needs `CONFIG_USB_CONFIGFS_F_FS`.

## The folder

`/home/shared` is the user's shared folder, on the read-write volume. It belongs to `oqvr-app`, the user of the installed
[programs](../../docs/packages.md), and a program that was installed with `--accept` can use it too. The PC sees this
folder and nothing else: not the system, not settings, keys, Wi-Fi passwords, the room's data or the headset's logs. A folder that
belongs to another user is refused, and so is one in RAM.

Copying an app's `.ipk` file into it installs nothing. [Installing](../../docs/packages.md#an-app-from-the-pc) takes a
command.

## What to know about copies

- **A copy that is cut off leaves part of the file**, under its real name. The PC reports the error; delete the file and
  copy it again.
- A file with the name of one that is there replaces it, from the start of the copy.
- When the storage is full, the copy ends with an error. The volume's file system keeps 5 % for the system (512 MB of
  10 GB), which a PC cannot fill. Installed programs share the rest with it.
- Hidden files and links that lead out of the folder are not shown.
- With the installer's interface beside it (a start without the app), an hour without a request there ends both, also during
  a copy.

## Safety

What the PC sends is treated as hostile.

- **The program that talks to the PC has no rights:** the user `oqvr-app`, no capabilities, at most 512 MB of memory, no
  network and no other process in view. Its file system holds the folder, its USB interface and its settings. If it cannot get rid of
  a right, it does not start.
- A PC that takes that program over has what it had before: the folder's files, and room on the storage. It can also end the
  program. It is then started again, up to five times in a row, and each time the cable's link drops for a moment, the
  network's too.
- A second process with root's rights starts it, watches the lock, the cable and the time, and ends it. It reads nothing from
  the PC.
- **At the lock** (`--locked FILE` exists) it is ended, a copy too, and it does not start before the PIN.
- Everyone who has the PC has the folder while it is switched on. There is no question for each file.
