# Hardware reference

Facts about the Meta Quest 2 ("Hollywood", Snapdragon XR2 / SM8250, 6 GiB) for running mainline Linux on it. The
[conventions](../README.md#conventions) explain the confidence labels. Numbers such as `0057` are patches in
[kernel/patches/](../../kernel/README.md).

For a port, start with power, SMMU, storage and display: they cover what Android leaves set up and what can damage a
headset.

| Page | Contents |
|---|---|
| [power-thermal.md](power-thermal.md) | PMICs, regulators, sensors, the charger and its limits |
| [battery-gauge.md](battery-gauge.md) | the fuel gauge |
| [cpufreq-thermal.md](cpufreq-thermal.md) | CPU frequency, temperature limits, idle |
| [fan.md](fan.md) | fan speeds, levels and control |
| [smmu.md](smmu.md) | how Linux takes over from Android's SMMU set-up |
| [storage.md](storage.md) | why Linux cannot write the internal storage, and the one exception |
| [display.md](display.md) | panel, DSI, display controller |
| [gpu.md](gpu.md) | Adreno 650, firmware, preemption |
| [video-decode.md](video-decode.md) | the video decoder and its speed |
| [audio.md](audio.md) | speaker, headphones, microphones |
| [syncboss.md](syncboss.md) | the sensor hub: IMU and its axes, controllers, proximity |
| [cameras.md](cameras.md) | the four tracking cameras |
| [wifi.md](wifi.md) | Wi-Fi and Bluetooth |
| [sensors-connectivity.md](sensors-connectivity.md) | USB, I2C, buttons and the rest |
| [quest-pro.md](quest-pro.md) | the Quest Pro on paper: what differs from the Quest 2, to size a port |
