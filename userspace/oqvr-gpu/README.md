# oqvr-gpu

A small test that the GPU starts and runs commands, without Mesa. Opening the GPU makes the kernel load its firmware, so
this is the first thing to try on a new kernel.

```sh
oqvr-gpu              # open the GPU and print its ids and limits
oqvr-gpu --write      # also run one command that writes to memory, and check the result
```

It ends by itself after 20 s at most if something hangs. The recipe `oqvr-gpu` builds it, but the root image does not
carry it: copy it over from `deploy/images/quest2/oqvr-gpu/`.

Exit codes: 0 ok; 1 usage; 2 no GPU found; 3 no buffers; 4 submit refused; 5 no answer in time (`--timeout`, 1 to 10 s,
default 2); 6 wrong result; 7 the 20 s limit; 8 a GPU fault during the run.
