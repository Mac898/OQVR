<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# sound

`oqvr-speaker.so` works on the sound just before the headset's speaker, in the streaming client and in the sound
servers. It does two things:

- **Protects the speaker, always.** A high-pass filter and limiters hold back deep bass, long loud passages and peaks.
  The limits are constants in `oqvr-speaker.h` and no setting changes them. **They are chosen without data:** no data
  sheet or measurement says what this speaker can take.
- **Tunes the sound, on by default.** More bass and treble and four cuts, chosen by ear with music and the headset on a table,
  not from a measurement. The values are in `preset`.

```sh
oqvr-speaker on                       # the tuning of the preset
oqvr-speaker on bass=3 cuts=none      # other values
oqvr-speaker off                      # the protection alone
oqvr-speaker status
```

Loaded, it adds 4 ms of delay, with the tuning on or off. Headphones pass unchanged.

**Without the library nothing plays on the speaker**: the client goes on without sound, and the sound server uses
headphones only. A program run by hand as root on the sound card itself is not limited.
