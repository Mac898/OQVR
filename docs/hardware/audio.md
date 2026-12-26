# Audio

**Works**: the speaker, the headphone jack with detection, and the microphones, at 48 kHz, 16-bit stereo. (observed) The
firmware for the audio DSP and the codec comes from the headset; the repository ships none. The sound settings are in the
[user guide](../user-guide.md), Bluetooth sound in [rootfs/](../../rootfs/README.md#sound-over-bluetooth).

```
ADSP --- primary MI2S --- cm710x codec --- MAX98502 amplifier --- speaker
                             |  |
                             |  +--- AK4331 --- headphone jack
                             +------ microphones
```

| Part | Facts (confirmed) |
|---|---|
| Card | `Quest2`: playback is PCM device 0, capture device 1 |
| MI2S | playback on SD1, capture on SD0; GPIO 138-141, master clock 19.2 MHz on GPIO 136 |
| cm710x | I2C 0x2c on `a80000.i2c`; firmware over SPI; LDO GPIO 147, reset 148, package select 144 held low |
| AK4331 | I2C 0x10 on the same bus; power-down GPIO 146, jack detect 121 (low: plugged in). Its clock comes from the cm710x |
| MAX98502 | one enable line, GPIO 145. **No gain, limit or protection of its own can be set** |
| Supplies | downstream holds pm8150 L15A on. The project DTS does not describe it, so Android's vote stays |

## Drivers

The series adds the `cm710x` driver and AK4331 support in `ak4375.c`, and extends the SM8250 card driver (`0072` to `0077`).
The codec's registers carry the RT5677's names. The driver loads `CM710X.bin` into the codec's RAM after each power-up and
writes nothing permanent. The microphones' noise and echo processing stays bypassed.

The ADSP already runs when Linux starts. `oculus,inherit-pas-shutdown` makes the kernel stop Android's image before it
loads its own, `qcom/sm8250/oculus/hollywood/adsp.mdt`.

## Mixer

The kernel sets no control and no default level. These must be set to hear or record anything:

| Path | Controls |
|---|---|
| Always | `PRI_MI2S_RX Audio Mixer MultiMedia1`, `MultiMedia2 Mixer PRI_MI2S_TX`, `Playback From Mux` = `AIF1` |
| Speaker | `Speaker Out Switch`, `Speaker Playback Switch`, `Speaker Playback Volume` |
| Headphones | `Headphone Out Switch`, `Headphone Playback Switch` and `Volume`, `AK4331 HPL Mixer LDACL Switch`, `AK4331 HPR Mixer RDACR Switch`, `AK4331 Digital Output Volume`, `AK4331 HP-Amp Analog Volume` |
| Microphones | `Mic Capture Switch`, `Mic Capture Volume` |

**Keep `Speaker Playback Volume` at 83 (-3 dB) or lower**, as this project's programs do; 87 is 0 dB. Their sound also goes
through the [speaker limits](../../userspace/sound/README.md). A program that opens the card itself is not limited: set the
volume to 63 (-18 dB) or lower before it plays.
