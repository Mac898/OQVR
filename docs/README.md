# Documentation

Read [safety.md](safety.md) first. Each component's own page is in its folder ([layout](../README.md#layout)).

| Page | For |
|---|---|
| [user-guide.md](user-guide.md) | using the app, the lobby and streaming |
| [safety.md](safety.md) | what can damage the headset, and who can reach it |
| [building.md](building.md) | building everything, from the kernel to the app and the PC server |
| [developer-guide.md](developer-guide.md) | how the system fits together, logs, contributing |
| [packages.md](packages.md) | making a program that installs on the headset |
| [booting.md](booting.md) | the jump into Linux, the USB link and the return to Android |
| [led-diag-code.md](led-diag-code.md) | reading the LED when a boot brings up no USB |
| [hardware/](hardware/README.md) | hardware reference, one page per topic |
| [release/roadmap.md](release/roadmap.md) | what is planned |
| [release/beta0.7.md](release/beta0.7.md), [beta0.6](release/beta0.6.md), [beta0.5](release/beta0.5.md) | release notes |

## Conventions

- Hardware facts are labelled *confirmed* (seen on the device or in the device tree it booted with), *observed* (measured
  with this project's stack), *strong* (read from source) or *inferred* (reasoning).
- "Downstream" is Meta's public kernel, <https://github.com/facebookincubator/oculus-linux-kernel>, and
  `oculus-linux-kernel: <path>` is a file in it.
- The project's device tree is `arch/arm64/boot/dts/qcom/sm8250-oculus-hollywood.dts`, shipped as a kernel patch.
