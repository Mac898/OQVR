<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# hands

Monado can track hands with its Mercury models, but their
[repository](https://gitlab.freedesktop.org/monado/utilities/hand-tracking-models) states no licence, so no build of this
project ships them. `oqvr-ht-models` downloads them onto the user's own headset instead. It is in the image when it was
built with `OQVR_HANDS=1`. Hand tracking has never run on a headset, and nothing starts it yet.

```sh
oqvr-ht-models notice            # what is downloaded, from where, and that no licence is stated
oqvr-ht-models fetch --accept    # download and check
oqvr-ht-models import /tmp --accept   # the same checks on files you copied there yourself
oqvr-ht-models status            # exit 0: ready, 1: none, 2: damaged
oqvr-ht-models remove
```

The files are checked against the sha256 and size in `ht-models.sha256`. They live in RAM and are gone after the session.
A failed download leaves hand tracking off and says why.
