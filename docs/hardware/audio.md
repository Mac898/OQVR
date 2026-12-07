# Audio: speaker, headphones, microphones

**Works.** The speaker, the 3.5 mm headphone jack and the microphones run at 48 kHz, 16-bit stereo, through the
ADSP and the primary MI2S port. Jack detect works. (observed) The ADSP and codec firmware come from your own
headset. None is shipped here. The microphone DSP effects (echo cancellation, beamforming, noise reduction) stay
in bypass.

Sources:
- Project DTS: `sound`, `&adsp`, `&q6afedai`, `&q6asmdai`, `&i2c8`, `&spi2`.
- Our patches: `kernel/patches/0072-*` to `0077-*` (`sound/soc/codecs/cm710x.c`, `sound/soc/codecs/ak4375.c`,
  `sound/soc/qcom/sm8250.c`), `0064-*` and `0065-*` (smp2p).
- Downstream (`oculus-linux-kernel`): `arch/arm64/boot/dts/oculus/hollywood/hollywood-audio.dtsi`,
  `techpack/audio/asoc/kona.c`, `sound/soc/codecs/cm710x.c`, `sound/soc/codecs/ak4331.c`.

The modules are listed in `kernel/modules-allow.txt`.

## Topology

```
ADSP (LPASS) --- primary MI2S (SoC drives bit and frame clock) --- cm710x I2S1
                 MCLK_1 19.2 MHz on gpio136 ---------------------- cm710x
cm710x: DAC -> MAX98502 speaker amplifier (enable gpio145)
        I2S2 (cm710x is master) -> AK4331 headphone DAC -> jack (detect gpio121)
        analog microphones -> ADC -> DSP (bypassed) -> I2S1 TX
```

| Item | Fact |
|---|---|
| Sound card | `qcom,sm8250-sndcard`, model `Quest2`: two PCM front ends (MultiMedia1 playback, MultiMedia2 capture) and the links "Primary MI2S Playback" and "Primary MI2S Capture". (confirmed, DTS) |
| MI2S lines | Playback on SD1 (`PRIMARY_MI2S_RX`, `qcom,sd-lines = <1>`), capture on SD0 (`PRIMARY_MI2S_TX`, `<0>`). Pins gpio138-141, MCLK on gpio136. (confirmed, DTS; downstream `qcom,msm-mi2s-rx-lines` and `tx-lines`) |
| cm710x | I2C 0x2c on SE8 (`&i2c8`, 400 kHz). Firmware over SPI on SE2 (`&spi2`, mode 3, up to 20 MHz, FIFO and SE DMA, no GPI). LDO enable gpio147, reset gpio148, package select gpio144 held low. MCLK_1 from the ADSP's clock provider. (confirmed, DTS) |
| AK4331 | I2C 0x10 on SE8. Power-down gpio146, jack detect gpio121 (low = plug present). The cm710x's I2S2 feeds it, not the SoC. (confirmed, DTS) |
| MAX98502 | An enable line only (gpio145), no I2C: a `simple-audio-amplifier` aux device of the card. (confirmed, DTS) |
| Supplies | Downstream gives every codec supply as a dummy regulator, and its audio dtsi holds pm8150 L15A on. The project DTS does not describe L15A, so the vote Android left stays. (confirmed) |

## Drivers

- cm710x (`sound/soc/codecs/cm710x.c`, `CONFIG_SND_SOC_CM710X`). The register names are the RT5677's, as in the
  downstream driver. The driver loads `qcom/sm8250/oculus/hollywood/CM710X.bin` from your headset: first a
  register list for clocks, routing and power, then DSP code written over SPI. After that it reaches the
  registers through the DSP's I2C bridge. It reloads the code after every power-down and writes only RAM.
- AK4331 (`sound/soc/codecs/ak4375.c`). Our patch makes the mainline AK4375 driver accept device ID 7, with the
  AK4331's registers and power-up sequence. The DAC has no master clock. With `asahi-kasei,bclk-ratio = <64>` its
  PLL runs from the cm710x's 64 fs bit clock. (observed: headphone tone on both sides)
- Card (`sound/soc/qcom/sm8250.c`). Adds the primary MI2S capture link and the jack.

## ADSP and firmware

- The ADSP is already running when Linux starts. `oculus,inherit-pas-shutdown` on `smp2p-adsp` makes the kernel
  stop that image before it resets the smp2p state. The remoteproc then loads and starts
  `qcom/sm8250/oculus/hollywood/adsp.mdt` from your headset. (confirmed, DTS comment and boot log)
- smp2p and GLINK need shared memory, so the DTS enables `/smem` and `tcsr_mutex`. The TCSR syscon stays off.
- AOSS QMP is off (`qcom,qmp` is deleted from `&adsp`). The ADSP boots without the load-state message. (observed)
- FastRPC is disabled. Its compute banks would need more SMMU streams.
- The apps SMMU driver takes over the ADSP's audio buffer stream (0x1801) when the q6asm DAIs bind
  ([smmu.md](smmu.md)). This logs the IOMMU core's "late IOMMU probe at driver bind" warning once. (observed)

## Mixer routing

The kernel sets no mixer control. Playback and capture need these:

| Path | Controls |
|---|---|
| Common | `PRI_MI2S_RX Audio Mixer MultiMedia1`, `MultiMedia2 Mixer PRI_MI2S_TX`, `Playback From Mux` = `AIF1` |
| Speaker | `Speaker Out Switch`, `Speaker Playback Switch`, `Speaker Playback Volume` |
| Headphones | `Headphone Out Switch`, `Headphone Playback Switch` and `Volume`, `AK4331 HPL Mixer LDACL Switch`, `AK4331 HPR Mixer RDACR Switch`, `AK4331 Digital Output Volume`, `AK4331 HP-Amp Analog Volume` |
| Microphones | `Mic Capture Switch`, `Mic Capture Volume` |

Playback is PCM device 0 of the card, capture is PCM device 1. There is no default level. (observed)

## Not known

- The microphone DSP effects, and the per-unit microphone calibration file the downstream driver reads. Neither
  is used.
- Bluetooth audio, which is not enabled.
