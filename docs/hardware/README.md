# Hardware reference

Facts about the Meta Quest 2 ("Hollywood", Snapdragon XR2 / SM8250, 6 GiB) as they matter for running
mainline Linux on it. Sources are the public downstream kernel
(<https://github.com/facebookincubator/oculus-linux-kernel>, cited as `oculus-linux-kernel: <path>`), this
project's own device tree (`arch/arm64/boot/dts/qcom/sm8250-oculus-hollywood.dts`, shipped as a kernel
patch), and simple observation of the device.

Each page says what is *confirmed*, *observed* (measured with this project's stack), *strong* (read from source)
or *inferred*.

| Page | Contents |
|---|---|
| [power-thermal.md](power-thermal.md) | PMICs, regulators, thermal sensors and downstream trips, fan hardware, charger and battery hardware, CPU clusters, watchdog and reset |
| [fan.md](fan.md) | The four fan levels, the 5 s mean they follow, the measured duty-to-speed curve |
| [cpufreq-thermal.md](cpufreq-thermal.md) | How the project kernel drives CPU frequency, CPU thermal throttling and CPU idle |
| [battery-gauge.md](battery-gauge.md) | The read-only TI bq27z561 fuel gauge |
| [smmu.md](smmu.md) | The apps SMMU inherit mode and the streams the kernel takes over |
| [storage.md](storage.md) | Read-only UFS, what the host driver refuses, the userdata handoff |
| [display.md](display.md) | Panel, DSI, display controller, the mainline display stack, screen off |
| [gpu.md](gpu.md) | Adreno 650 and GMU: hardware, firmware, the zap shader, preemption, status |
| [video-decode.md](video-decode.md) | The Venus video decoder: firmware, clock scaling, measured decode rates |
| [audio.md](audio.md) | Speaker, headphones and microphones: codecs, ADSP, mixer routing |
| [sensors-connectivity.md](sensors-connectivity.md) | USB, I2C devices, input, with pointers to the audio, syncboss and camera pages |
| [syncboss.md](syncboss.md) | The sensor-hub MCU: SPI link, framing, the commands the driver sends |
| [cameras.md](cameras.md) | The four OV7251 tracking cameras: MCU-driven power, CSIPHY map, trigger, frame config, frame rate, slot schedule |
| [imu-axes.md](imu-axes.md) | IMU axis frame, conversion to OpenXR, timestamp and gyro scale |
| [wifi.md](wifi.md) | QCA6390 Wi-Fi/Bluetooth: hardware, firmware, power cycling, current status |

## What works on mainline today

- USB Ethernet gadget and telnet shell
- All 8 CPU cores, cpufreq, CPU thermal zones, CPU idle on cores 0 to 6
- The fan
- The read-only battery gauge, and charging at a capped current
- The syncboss IMU stream (about 987 Hz), tracking-camera commands, the proximity sensor and the controller link
- The power and volume keys
- The display (bonded DSI, 120 Hz) with the framebuffer console
- The GPU, with optional preemption
- Hardware video decode
- Audio: speaker, headphones, microphones
- Wi-Fi
- The four tracking cameras (with the display up)
- The IPD slider
- Read-only UFS with the userdata handoff
- A return to Android

Bluetooth is not enabled.
