# Roadmap: beta0.6 to beta1.0

A plan, not a promise: the order and content change as work lands. Each release stays a developer beta until 1.0.
What ships in each release is in its own notes in this folder ([beta0.5](beta0.5.md)).

## beta0.6: build system and more streaming options

- Yocto as the build system. It builds what the kexec path loads (kernel, initramfs, the read-only root image the
  app carries); there is no flashable image.
- More ways to stream: ALVR and Steam Link beside WiVRn.
- Floor height found automatically (beta0.5 sets it by touching the floor with a controller).
- The PC added once in the app and remembered across launches, with an option to connect to it automatically.
- Controller tracking that holds through very fast play.

## beta0.7: Bluetooth and menus in the headset

- The Bluetooth stack on the QCA6390 (its firmware is loaded into RAM at each power-up; nothing is flashed).
- Menus inside the headset for Wi-Fi, volume and pairing.
- Status and warnings shown in the headset (battery, heat, connection), not only in logs.

## beta0.8: offloads, power and charging

- Hardware offloads: display composition by the display engine's planes, so the GPU skips a full-screen pass;
  work moved to the DSPs where it saves power.
- Lower power: a deeper sleep than the current display-off sleep, cluster idle, and memory bandwidth votes sized
  to what 120 Hz needs.
- Real charging above the current 0.5 A keepalive, step by step.
- Pairing new controllers.

## beta0.9: hands and the world around you

- Hand tracking.
- A boundary drawn and kept by the headset.
- Passthrough from the tracking cameras.
- Later, with the hands work: finger tracking on a held controller.

## beta1.0: polish

- An install and update path for people who are not developers.
- Fixes and polish across the stack.

## Also open

- Several layers composited cheaply (stock Quest OS does it, so the hardware can).
- H.264 decode without picture artefacts (HEVC is the default and clean).
- IPv6.
- Other headsets: Quest Pro should be an easy port and Quest 3 / 3S need a kexec loader; contributions are welcome
  (see the [README](../../README.md#hardware)).
