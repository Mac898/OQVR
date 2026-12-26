# CPU frequency, temperature limits and idle

**CPU scaling works. The clock limits for a hot chip have not run on a headset.** The fan has [its own page](fan.md).

## CPU frequency

The driver takes its table from the hardware (`cpufreq_hw`, EPSS block at 0x18591000), as downstream does.

| Policy | CPUs (MPIDR) | Range, kHz | Steps |
|---|---|---|---|
| policy0 (silver) | 0-3 (0x000-0x300) | 300000 - 1804800 | 17 |
| policy4 (gold) | 4-6 (0x400-0x600) | 710400 - 2419200 | 18 |
| policy7 (prime) | 7 (0x700) | 844800 - 2841600 | 20 |

The default governor is `schedutil`. To cap a cluster, write its `scaling_max_freq`. The board's DTS deletes the CPUs'
operating-point tables. As a side effect, L3 and memory bandwidth stay where Android left them and don't follow the CPU
frequency. (inferred) Linux does not set up the hardware's own limits (LMh), and neither did downstream.

## Temperature limits

The limits are the vendor kernel's (`kona-thermal.dtsi`, `hollywood-thermal.dtsi`), set in the board's DTS (patches `0225` to
`0228` and `0231`). The CPU and GPU limits act on 5 s means, each in a zone of its own that takes the highest of its sensors.

| Zone | From | What happens |
|---|---|---|
| `cpu-gold-thermal` | 90 C | gold CPUs at most 1478400 kHz |
| `cpu-prime-thermal` | 90 C | prime CPU at most 1075200 kHz |
| `gpu-max-thermal` | 95 C | the GPU goes down step by step while it gets hotter |
| | 100 C | the GPU at most 400 MHz (this project's addition) |
| package memory | 95 C | gold and prime CPUs go down step by step |
| Wi-Fi, video, memory, DSP, camera, compute, NPU | 100 C | the GPU at most 400 MHz |
| each CPU, cluster and GPU sensor | 115 C | the return to Android |

The silver CPUs are never limited. If a sensor cannot be read, the three mean zones report a fixed 90 or 100 C so that their
limit applies. That is not a measurement: a program that judges temperatures must leave these zones out. The monitor stops
the client at 110 C ([limits](../user-guide.md#battery-and-heat)).

Peaks by load: 55-56 C with 8 cores busy, 69 C in a 20 minute video stream, 73.6 C in a worn stream, and 81 C in SteamVR's
test application with the fan at full speed. The highest single reading was 84.5 C, seconds after a start. (observed)

## CPU idle

CPUs 0 to 6 use the per-core power collapse state (PSCI `0x40000004`) with downstream's latencies. (observed) CPU 7 stays
out of it, as downstream. The cluster state is not used. The timer that wakes sleeping CPUs is the SoC's memory-mapped one.

System suspend is refused unless `CONFIG_QUEST2_SLEEP_GUARD` allows it: only short suspends that an alarm ends, during the
headset's sleep on battery. It is off by default. One suspend has run on a headset ([sleep](../../initramfs/README.md#sleep)).
