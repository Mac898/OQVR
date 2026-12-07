# Hardware reference

Facts about the Meta Quest 2 ("Hollywood", Snapdragon XR2 / SM8250, 6 GiB) that matter for running mainline
Linux on it, and what the project kernel does with them. Sources:

- the public downstream kernel (<https://github.com/facebookincubator/oculus-linux-kernel>), cited as
  `oculus-linux-kernel: <path>`;
- the project device tree, `arch/arm64/boot/dts/qcom/sm8250-oculus-hollywood.dts`, shipped as a kernel patch;
- measurements on the device with this project's stack.

Facts are labelled *confirmed* (seen on the device or in the device tree it booted with), *observed* (measured
with this project's stack), *strong* (read from source) or *inferred* (reasoning), as in
[../README.md](../README.md#conventions).

| Page | Contents |
|---|---|
| [power-thermal.md](power-thermal.md) | PMICs, regulators, thermal sensors and downstream trips, the charger and its keepalive, CPU clusters, watchdog, reset and power key |
| [fan.md](fan.md) | Fan hardware, the four fan levels, the 5 s mean they follow, the measured duty-to-speed curve |
| [cpufreq-thermal.md](cpufreq-thermal.md) | CPU frequency control, CPU thermal throttling and CPU idle |
| [battery-gauge.md](battery-gauge.md) | The read-only TI bq27z561 fuel gauge and the PMIC gauge |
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

What works: the support table in the [top-level README](../../README.md#status).
