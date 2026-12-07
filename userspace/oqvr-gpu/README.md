# oqvr-gpu

A bounded first-open and command-submission test for the Adreno 650. Static aarch64, no Mesa.

    oqvr-gpu [--write] [--timeout SECONDS]    (1-10 s, default 2)
    oqvr-gpu --version

- Opens the first `/dev/dri/renderD128..135` whose driver is `msm`. The first open of the render node makes the kernel
  load the GPU (firmware, GMU boot, hardware init, zap shader).
- Reads and prints `gpu_id`, `chip_id`, `gmem_size`, `max_freq`, `va_start`, `va_size`, `suspends`, `faults`.
- `--write`: allocates two 4 KiB write-combined buffers, writes one command stream of a single `CP_MEM_WRITE` type-7
  packet that stores four pattern words into the second buffer, submits it on the 3D pipe (default queue), waits for
  the fence (`--timeout`), and checks the words from the CPU. No shader, draw state or display.
- A 20 s SIGALRM backstop ends the tool if any call hangs. Closing the node frees everything.

Exit codes: 0 ok; 1 usage (nothing opened); 2 no msm render node or GPU/chip id unreadable; 3 buffer setup; 4 submit
refused; 5 fence not signalled / CPU wait failed; 6 pattern mismatch; 7 SIGALRM backstop; 8 a GPU fault counted
(`MSM_PARAM_FAULTS` grew) during the run.

## Build

```
KSRC=<linux 6.18 tree> userspace/oqvr-gpu/build.sh    # -> userspace/oqvr-gpu/out/oqvr-gpu, SHA256SUMS
```

Needs `aarch64-linux-gnu-gcc` with a static glibc; `KSRC` provides the uapi headers, as for [oqvr-cam](../oqvr-cam/README.md).
The binary is reproducible.
