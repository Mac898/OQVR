# installer/

The web page that will install OQVR on a Quest 2 whose bootloader is already unlocked. **It cannot install yet:** the
steps that need fastboot stop with "not built yet", and the installer on the headset refuses to write. It reads the
headset's state, fetches and checks a system image, and backs up a headset that runs the installer. For one whose
partition table is damaged it offers the repair, or the table from the backup. Before it erases anything it says what is
lost, and asks once. At the first start of Linux it can save the recovery key to a file. No real headset has been read
with it.

It needs Chrome or Edge on a PC, for WebUSB. Files from this folder are all it loads. The one other address it may contact is
the update server, when you ask it to look for versions.
Licence: GPL-3.0-or-later.

| File | What it does |
|---|---|
| `index.html`, `style.css`, `main.js` | the page |
| `fastboot.js` | reads variables from a headset in fastboot mode; `getvar` is the only command in it |
| `headset.js` | decides whether an installation could start: model, lock, battery |
| `image.js` | checks a system image: signature, model, size, every part |
| `images.js` | the signed list of images on the update server, and the download |
| `link.js` | talks to the installer, or to a running Linux, over [the headset's own USB interface](../userspace/oqvr-usb/README.md) |
| `backup.js`, `sha256.js` | saves the headset's storage into a folder while it arrives; one that was cut short goes on where it stopped |
| `70-oqvr.rules` | lets you reach the headset without root on Linux |
| `steps.js` | the steps, what each one writes, and what an interruption means |
| `headset/` | the headset's side: backup, partitions, writing the system. It works on image files only ([README](headset/README.md)) |
| `release-key.js` | the public key that images are checked with |

## Trying it

WebUSB works on `localhost` without HTTPS:

```sh
python3 -m http.server 8000 --bind 127.0.0.1 --directory installer
```

[`tools/system-image.py`](../tools/README.md#system-image) makes an image. For a key of your own:

```sh
tools/image-key-new.sh KEYS          # a folder outside every repository
tools/system-image.py make RELEASE --key KEYS/oqvr-image.pem --pub KEYS/oqvr-image-pub.pem --out oqvr.img
```

Put the text between the BEGIN and END lines of `oqvr-image-pub.pem` into your copy of `release-key.js`.

## Hosting

The images lie on the update server under `system/`, with the list that
[`tools/image-list.py`](../tools/README.md#system-image) makes. That server must allow requests from the page's address
(CORS).

The page's content policy is in `index.html`. The server should also send `frame-ancestors 'none'`, which a page cannot set
for itself.
