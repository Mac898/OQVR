# oqvr-usb/

A USB interface of the headset's own, beside the network link, for the [web installer](../../installer/README.md) and
[`oqvr-usb.py`](../../tools/README.md#oqvr-usb). A browser may open it, on Windows without a driver to install.

**It has not run on a headset.** Only a start without the app uses it, which no release has yet. It refuses every
request that writes, unless it is started for tests on image files.

| File | What |
|---|---|
| `oqvr-usbd.c` | the program that answers. One static C program without a library; it opens no partition and no disk itself |
| `oqvr-usb-gadget` | adds the interface to the USB gadget while the program runs, [the file share](../oqvr-files/README.md) too if asked, and puts the gadget back afterwards |
| `oqvr-usb-switch` | what the menu's "Connect to PC" starts: [the file share](../oqvr-files/README.md), and on a start without the app this interface too |
| `oqvr-usb-helper` | does the work of each request, through [`oqvr-store`](../../installer/headset/README.md) |

Licence: GPL-3.0-or-later.

```sh
aarch64-linux-gnu-gcc -O2 -static -pthread -o oqvr-usbd oqvr-usbd.c ../../installer/headset/sha256.c
oqvr-usb-gadget --landing oqvr.mltech.au/install oqvr-usbd --role installer --helper oqvr-usb-helper
```

The kernel needs `CONFIG_USB_CONFIGFS_F_FS`. While the interface is added or removed the USB network link drops for a
moment.

## Who may do what

There are two roles. The **installer** runs from RAM and may read the storage. The **system** is the installed Linux; it
takes a system image, gives a report and restarts, and gives no partition away.

- **In the installer, starting it is the consent.** Somebody unlocked this headset, brought it into fastboot by hand and
  started the installer from the PC. The page and the tool ask once, before the first write, and say what will be lost.
- **In Linux, the menu's switch is the consent.** This interface is there only while it is on, see below.
- The headset itself asks nothing: it cannot tell which page or program is at the other end, and in the installer it has no
  picture to ask with.
- **A PIN is never typed on the PC**, where another program could read it. While the headset waits for its PIN, everything
  is refused (`--locked`).
- **An image must be signed**, whoever sends it. Nothing is written with the battery below 50 %.
- **No room for Linux without a backup:** `make-room` is refused until the PC has had every region of the storage read to its
  end since the installer started. This guards against a step left out, no more: the headset cannot see whether the PC kept
  anything. The page and the tool make sure of that, by reading the files back.

What this does not stop: whoever controls the PC during an installation controls the headset, and somebody who holds a
headset with an unlocked bootloader can start any program on it.

## Protocol, version 1

A vendor interface, class `ff`, subclass `4f`, protocol `51`, with one bulk endpoint each way. Everything is a frame: 16
bytes, sent as a USB transfer of their own, then the content as a second one. Numbers are little-endian.

| Bytes | |
|---|---|
| 0 | `OQU1` |
| 4 | kind: 1 request (from the PC), 2 done, 3 refused, 4 information, 5 data |
| 8 | the content's length: a request at most 255, text at most 64 KiB, data at most 128 KiB |
| 12 | zero |

Requests are words of printable ASCII with one space between them. One is answered at a time: any number of information
and data frames, then "done" or "refused". Refused is a word for programs and a sentence for people.

A connection begins with a **reset**, a control request to the interface (`bmRequestType` 0x41, `bRequest` 1, no data).
The headset drops what it was doing; it refuses the reset while it writes to the storage. Then:

    hello 1 NONCE        ->  NONCE oqvr-usb 1 TOKEN role=installer writes=closed model=hollywood ...

NONCE is 16 hex digits of the PC's choice. The PC skips everything that comes before an answer with it: the rest of a
transfer that was cut off. `recovery-key=waiting` is among the words while the headset waits for the PC to take that key.
Every later request starts with TOKEN, so a program that takes over the device has to greet first.

| Request | Role | |
|---|---|---|
| `list` | installer | the regions of the storage, as `oqvr-store list` prints them |
| `read UNIT/REGION FROM TO` | installer | reads the whole region, sends its bytes from FROM up to TO, then `SIZE SHA256` of the region |
| `table`, `plan` | installer | the state of the partition table; the sizes that fit |
| `make-room SIZE TABLE` | installer | writes: Linux's partitions. TABLE is what `plan` printed |
| `stock TABLE`, `repair` | installer | write: the partitions as Android had them; a table that was cut off |
| `restore UNIT/REGION LIST SIZE` | installer | writes: one region. The PC sends LIST bytes, the backup's list, then the region's SIZE |
| `restore-table LIST SIZE` | installer | writes: the same for the partition table. The data is the regions `head` and `tail` |
| `image SIZE` | both | writes: the PC sends a system image. The first MiB, with everything that is signed, is checked before anything is written |
| `report` | both | the report's data |
| `restart android` or `linux` | both | |
| `recovery-key` | system | the recovery key, 24 digits, while the first start shows it |

Information is `wait` (every 2 seconds, so silence means the link is dead) or `send N`: the PC sends one data frame of N
bytes. It sends none unasked.

A `read` also gives `sum N SHA256` for every piece of 4 MiB, the last one shorter, sent or not. So a copy that was cut short
goes on: the PC keeps what it has, asks for the rest, and afterwards asks again for each piece whose sum is not that of its
file. All sums and the region's hash come from one pass over the storage. A copy is good when they all fit.

Signatures are not part of the protocol. An image carries its own, with room for a second kind.

## The helper

`oqvr-usbd` runs one program for everything that touches the storage, with the request as its arguments. Exit 0 is done; for
anything else the last line of its output is the reason the user reads. Input that ends early means that the cable was
pulled. A helper that writes is never killed: it ends its write whatever the PC does.

| Arguments | Input | Output |
|---|---|---|
| `list`, `table`, `plan`, `stock TABLE`, `repair`, `make-room SIZE TABLE` | | text |
| `read UNIT/REGION`, `report` | | data |
| `image SIZE` | the image. Its signature is checked before the first write | text |
| `restore-table FILE` | the regions `head` and `tail`. FILE is the backup's list | text |
| `restore UNIT/REGION FILE` | the region. FILE is the backup's list | text |
| `restart android` or `linux` | | |
| `recovery-key` | | the key. It is read from `/run/oqvr-state/recovery-key` |

What comes from a backup is checked in one place, `oqvr-store`: the list, the headset's name in it, and the data's sums.
The page and the tool only pass the table on.

**To do:** `report` and `restart` have no helper yet.

## The switch in Linux

The menu's "Connect to PC" is the user's only consent, so whatever draws the menu keeps to this:

- **On** starts `oqvr-usb-switch`: `oqvr-usb-gadget --files ... oqvr-usbd --role system --helper ... --locked FILE --cable FILE --battery FILE`. **Off** sends it
  SIGTERM, which also cuts off an update that is being written; the system in use is not touched by that.
- It is off by default, and off again after a start of the headset. No app may switch it on.
- **It ends by itself**, and the menu then shows it as off:

| When | Why |
|---|---|
| the cable was out for 10 seconds | the next PC is another one. A PC that sets the link up anew takes less |
| FILE of `--locked` exists | the headset may be in other hands |
| no request came for an hour, also without a cable | a forgotten switch would serve the next PC the headset charges at |

  A request that has begun is finished first, unless the cable is out.
- **Whether the cable is out** is the charger's word, `input no` in FILE of `--cable`. The headset's USB controller does
  not see a cable go, only a quiet bus, as when the PC sleeps. So a PC that sleeps ends nothing, unless it cuts the
  power of its USB port for 10 seconds: that cannot be told from a pulled cable.
- **While it is on, the headset does not go to sleep because it was taken off**: the user is at the PC then.
- **Lock:** make FILE before the screen goes off for a lock, remove it after the right PIN. The switch cannot be turned on
  while it is there. FILE lies in a folder that only root can write.
- While it is on, a PC can write a signed system beside the one in use, take a report and restart the headset, and use the
  user's shared folder. Nothing else.

## The recovery key

The first start shows the key. If the user picks "Save on PC" there, `oqvr-state` puts it in `/run/oqvr-state/recovery-key`
and starts this interface; when the user goes on, both are gone. In between any program on that PC that may open the headset
can take it. The page and the tool offer to save it only while the headset says that it waits. They write it to the file the
user names and nowhere else, and never show it. It is in no log and no report.
