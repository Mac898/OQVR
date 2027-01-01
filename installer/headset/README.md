# installer/headset/

`oqvr-store` is the installer's part that will run on the headset: it reads the backup, divides the storage, writes the
system and undoes all of it. **It works on image files only and refuses block devices.** No headset has been read or
written with it.

One static C program without a library, for an initramfs. `build.sh OUT` makes it with `aarch64-linux-gnu-gcc`; with
`CC=gcc` it runs on a PC. The commands are in the head of `main.c`.

| File | What it does |
|---|---|
| `main.c` | the commands, and the order of their writes |
| `gpt.c` | the partition table: check, plan, write, repair |
| `image.c` | signed systems: check, write, which one to start |
| `backup.c` | the backup's list, reading it, putting single partitions back |
| `io.c` | opening, reading and writing the storage |
| `sha256.c` | SHA-256, with the processor's instructions if it has them. `oqvr-usbd` uses it too |
| `tweetnacl.c`, `tweetnacl.h` | Ed25519, from <https://tweetnacl.cr.yp.to/> (20140427), unchanged but for a comment at the top |

Licence: GPL-3.0-or-later; TweetNaCl is in the public domain. On the PC, [`headset-backup.py`](../../tools/README.md#headset-backup)
stores and checks the backup.

## The partitions

Android's last partition, `userdata`, gets shorter. Behind it come `oqvr_sys1` and `oqvr_sys2` (1 GiB each) and
`oqvr_state` (10, 40, 90 GiB, or all but 16 GiB for Android). A size that does not fit is refused. Every other entry
stays as it is. The program changes a table only if both copies are right and hold exactly the partitions of a Quest 2,
or those and ours. It also refuses while a Quest OS update is not finished: a part of Android is in `userdata` then.

## If it is interrupted

Each copy of the table is written only while the other one is right on the storage, and everything written is read back.

| Command | Cut off | What is left | What to do |
|---|---|---|---|
| `make-room` | while it clears `userdata`, `metadata` and the places of ours | the old table; Android's data is gone, and it starts anew | again |
| | in the second copy of the table | the old table in the first copy | `repair`, then again |
| | in the first copy | the new table in the second copy. **Android does not start** | `repair` |
| `stock` | while it clears our partitions | the old table; Linux is gone, Android as before | again |
| | in the table | as with `make-room` | `repair`; again if `table` says "installed" |
| `repair` | anywhere | one right copy, as before | again |
| `restore-table` | in the second copy | no copy, as before | again |
| | in the first copy | the second one | `repair` |
| `restore` | anywhere | that partition is half old, half new | again, from the backup |
| `write-system` | anywhere before its last write | no system in that partition; the other one is untouched and starts | again |
| `mark` | anywhere | the mark is there or not | nothing: a lost "tried" gives one more try, a lost "good" the older system |

`table` tells the states apart. "Again" and "repair" mean starting the installer from the PC once more: nothing on the
headset is needed for that.

## Which system starts

`pick` takes a newer system that was never tried, then the newest good one. The started system marks itself "tried" at
once and "good" when it is up, so one that hangs is passed over the next time. With none left, Android starts.
`--other` picks the other one, also a tried one. An update goes to the partition that is not running, and never over the
only good system.

## Back to stock

`stock` clears our partitions and gives their space back to `userdata`. Android's data stays; a factory reset in Android
makes the space usable. Before it, put Android's own `recovery` back and choose Android at power-on.

`restore` puts back `persist`, `super`, `xros_a` and `xros_b`. Like `restore-table` it needs the backup's list, and refuses
the backup of another headset. `super` fits only the Quest OS version the backup was made with. The rest of the backup is kept for reference: old lock, key and request
data beside a newer Android could lock it out.
