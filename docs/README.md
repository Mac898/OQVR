# Documentation

Documentation for mainline Linux on the Meta Quest 2 (SM8250, board "hollywood"). It describes what exists
today: how to boot the kernel, what runs on the headset after it boots, and the hardware facts the device tree
is based on. [safety.md](safety.md) lists the risky areas of the hardware.

| Page | What it covers |
|---|---|
| [user-guide.md](user-guide.md) | Using the beta: requirements, the app's settings, the lobby, streaming from a PC, sleep, return to Android, recovery |
| [developer-guide.md](developer-guide.md) | How the system fits together, repository layout, tools, logs, the core plan, contributing |
| [building.md](building.md) | Building everything in order: kernel, initramfs, userspace bundles, root image, PC server, APK |
| [release/beta0.5.md](release/beta0.5.md) | Release notes of beta v0.5: what it contains, supported Quest OS, install, known limits |
| [release/roadmap.md](release/roadmap.md) | The plan for beta0.6 to beta1.0 |
| [safety.md](safety.md) | Risky areas: storage, MCU and radio firmware, charger and gauge, regulators and panel power, secure memory, Wi-Fi power, the root shells |
| [booting.md](booting.md) | Booting with quest-kexec (inputs, what the kernel expects of the loader), the apps SMMU inherit mode, the USB Ethernet link and its optional telnet shell, the monitor, returning to Android |
| [initramfs.md](initramfs.md) | The initramfs: contents, what the init does, the dead-man, the monitor and its rules, logs, the client supervisor, state files, log lines |
| [rootfs.md](rootfs.md) | The stage-2 Alpine rootfs: contents, how it is entered on the headset |
| [userspace.md](userspace.md) | Turnip, Monado, the SLAM add-on, WiVRn, the camera and GPU tools, SSH over Wi-Fi |
| [led-diag-code.md](led-diag-code.md) | The front LED stages and the init's blink code for boots with no USB device controller (decoder: `tools/led_code.py`) |
| [hardware/](hardware/README.md) | Hardware reference, one page per topic |

Hardware pages:

| Page | Topic |
|---|---|
| [hardware/power-thermal.md](hardware/power-thermal.md) | PMICs, regulators, thermal, fan, charger, CPU clusters, reset |
| [hardware/fan.md](hardware/fan.md) | The four fan levels and the temperature they follow |
| [hardware/cpufreq-thermal.md](hardware/cpufreq-thermal.md) | CPU frequency control, throttling and idle in the project kernel |
| [hardware/battery-gauge.md](hardware/battery-gauge.md) | Read-only TI bq27z561 gauge |
| [hardware/smmu.md](hardware/smmu.md) | The apps SMMU inherit mode and the streams the kernel takes over |
| [hardware/storage.md](hardware/storage.md) | Read-only UFS and the userdata handoff |
| [hardware/display.md](hardware/display.md) | Panel, DSI, display controller, screen off |
| [hardware/gpu.md](hardware/gpu.md) | Adreno 650: hardware, firmware, zap shader, preemption |
| [hardware/video-decode.md](hardware/video-decode.md) | Venus video decoder |
| [hardware/audio.md](hardware/audio.md) | Speaker, headphones, microphones |
| [hardware/sensors-connectivity.md](hardware/sensors-connectivity.md) | USB, I2C, input |
| [hardware/syncboss.md](hardware/syncboss.md) | Sensor-hub MCU: link, framing, commands |
| [hardware/cameras.md](hardware/cameras.md) | The four tracking cameras |
| [hardware/imu-axes.md](hardware/imu-axes.md) | IMU axis frame |
| [hardware/wifi.md](hardware/wifi.md) | QCA6390 Wi-Fi/Bluetooth |

## Status

The mainline 6.18 kernel boots on the headset through quest-kexec. What works, part by part: the support table in
the [top-level README](../README.md#status).

## Conventions

- Hardware facts are labelled *confirmed* (seen on the device or in the device tree it booted with), *observed*
  (measured with this project's stack), *strong* (read from source) or *inferred* (reasoning). An inferred fact
  is never presented as confirmed.
- Downstream references of the form `oculus-linux-kernel: <path>` point into the public downstream kernel,
  <https://github.com/facebookincubator/oculus-linux-kernel>. The project's own device tree is
  `arch/arm64/boot/dts/qcom/sm8250-oculus-hollywood.dts`, shipped as a kernel patch.
- The boot vehicle is in [loader/](../loader/README.md) (GPL-2.0), from <https://github.com/Mac898/quest-kexec> (fork
  of <https://github.com/YusufOzmen01/quest-kexec>).
