# installer/

The web page that will install OQVR on a Quest 2 whose bootloader is already unlocked. **It cannot install yet:** it reads
the headset's state, checks a system image and shows the steps. Every step stops with "not built yet". No real headset has
been read with it.

It needs Chrome or Edge on a PC, for WebUSB. Files from this folder are all it loads, and it contacts no other address.
Licence: GPL-3.0-or-later.

| File | What it does |
|---|---|
| `index.html`, `style.css`, `main.js` | the page |
| `fastboot.js` | reads variables from a headset in fastboot mode; `getvar` is the only command in it |
| `headset.js` | decides whether an installation could start: model, lock, battery |
| `image.js` | checks a system image: signature, model, size, every part |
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

The page's content policy is in `index.html`. The server should also send `frame-ancestors 'none'`, which a page cannot set
for itself.
