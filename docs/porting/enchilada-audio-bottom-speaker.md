# OnePlus 6 bottom-speaker audio

## Current implementation — 6 December 2026

The new `CONFIG_HAKIOS_ADSP845=y` driver is built into the Enchilada kernel.
`drivers/audio/hakios.adsp845.c` ports the SDM845 PAS/SMP2P/GLINK/QRTR/APR/AFE/ASM
transport from the local 6T checkout. Its TFA9894 backend has been replaced with
Enchilada MAX98927 code. Legacy Redwood ADSP, speaker and sound drivers remain
excluded; their addresses and amplifiers do not match this phone.

This is an implementation ready for hardware testing. Compilation, mock fault
injection and APFS validation passed. **No audible playback has yet been confirmed
on the OnePlus 6 with this build.** A registered sink or accepted frame count alone
is not proof of sound.

### Board route and guardrails

- This phone's `/media/filip/BuildDrive/enchilada-oos11.fdt` confirms the ADSP region
  at `0x8c500000`, size `0x1a00000`, PAS image 1, and audio SMMU stream `0x1821`.
- Quaternary MI2S RX (`0x1006`), data SD1, GPIO58–61, 48 kHz stereo I2S, 16 bits.
- MAX98927 at I2C4 `0x3a`, reset GPIO69 active low. Its protocol is a 16-bit
  big-endian register address with 8-bit data, unlike the 6T's amplifier.
- Only the bottom speaker is connected. No WCD9340 receiver, microphone, headset
  or Bluetooth audio route has been implemented by this change.
- Setup disables both amplifier enable controls first, selects PCM rather than
  PDM/tone input, disables feedback transmit channels, then enables output last.
  Every ordinary write is read back. Any failed setup attempts both shutdown writes.
- Gain starts at +3 dB analog (code 1; code 0 is mute), -8 dB digital, with 24 dB
  software attenuation and the existing -20 dBFS PCM limiter. Boost is limited to
  6.5 V/1 A. This is intentionally a quiet first implementation, not calibrated
  production speaker tuning.
- Identity currently accepts revision `0x40`–`0x4f`; the actual phone's revision
  remains to be measured. A different valid revision needs investigation, not
  blind amplifier writes.
- While enabled, status 1/2 is checked every 200 ms. A failed read or nonzero raw
  status mutes for the rest of the run. This conservative policy may also stop on
  a benign status; its bit-level interpretation still needs board testing.
- The 6T loader's raw persistent RAM black-box writes were removed. Enchilada
  uses its existing kernel and loader logging channels.
- Normal controlled return closes the playback stream and shuts down the DSP.
  The panic path attempts direct amplifier shutdown without sleeping.

### iOS connection and startup images

The existing CoreAudio HAL plug-in writes 48 kHz PCM to `/dev/hakios-audio`.
The new driver registers a hardware sink with that existing device. It uses its own
SMMU context under the shared allocator lock and preserves the modem/Wi-Fi paths.
Its firmware is the phone's own `fw-modem/image/adsp.mdt` and split `adsp.bNN`
files, staged in the resident image by `MODEM=1` and exposed as `/fw/image`.

`userland/src/enchilada_services.c` and
`userland/com.hakios.enchilada-hardware.plist` are installed in **root.apfs**.
The root job requests the new kernel's audio startup once through
`kern.hakios.adsp845_start=1`. It also enables the charging policy and writes
20-second diagnostics to `/private/var/hakios/charging-audio.log` on persistent HFS+.
The service needs the matching **hakios-kernel**; root.apfs cannot supply the
kernel's hardware driver by itself. Existing boot arguments for other drivers
remain applicable; no extra audio boot argument is required for normal startup.

`adsp8=N` remains a manual diagnostic override: stages 1–11 transport, 12–13
amplifier probe/mute, 14 AFE, 15 stream with amplifier muted, 16 quiet diagnostic
tone, 17 iOS playback. When 17 follows, stage 16 skips its tone. The normal root
service requests stage 17 with DSP keep enabled. This is one start per kernel boot;
failed bring-up requires investigating its failing stage and rebooting before retry.

Useful kernel diagnostics:

| Name under `kern.hakios` | Meaning |
| --- | --- |
| `adsp845_state` | 0 idle, 1 starting, 2 sink registered, 3 stream ended, negative failing stage |
| `adsp845_step` | Last bring-up stage |
| `adsp845_amp_revision` | MAX98927 identity byte |
| `adsp845_amp_on` | Driver's verified amplifier enable state |
| `adsp845_amp_fault` | Raw status 1/2 packed as a word; -1 setup failure, -2 failed status read |
| `adsp845_frames_in` | Frames accepted from iOS |
| `adsp845_frames_fed` | iOS frames submitted to DSP playback buffers |

A successful next test needs firmware authentication, APR/AFE/ASM success, ongoing
DSP period completions, advancing frame counters during iOS playback, no amplifier
fault, and the owner actually hearing audio from the bottom speaker.

### Validation and provenance

`tools/test-enchilada-power-audio.c` exercises the real charger and amplifier
configuration policies with ASan/UBSan and failed-transfer injection at every setup
write. It verifies limits, enable ordering, mute/gain semantics, thermal and
unplugged handling, preservation of unrelated charger bits, and shutdown attempts.
It does not emulate DSP firmware, I2C electrical behavior or the physical speaker.

Kernel build: `logs/enchilada-charging-audio-kernel-20261206-verified.log`.
Image build: `logs/enchilada-charging-audio-images-20261206.log` and the final small
image refresh `logs/enchilada-charging-audio-root-20261206.log`. Both APFS images
are checked with apfsck and file-by-file read-back. The local build permits its
known kext export-list check failures; the actual compile and link must succeed.

The local transport reference is
`/media/filip/BuildDrive/hakios-fajita-new/hakios-xnu-kernel/drivers/audio/hakios.adsp845.c`.
That checkout's base commit is `b83b2ac19be23651403aca0a77855b1a68b3946d`
(remote `https://github.com/kiwiiiii-eth/hakios-xnu-kernel`). This port is not a
claim that the 6T's amplifier configuration works on Enchilada.

Primary references: [Linux MAX98927 driver](https://github.com/torvalds/linux/blob/master/sound/soc/codecs/max98927.c),
[Linux OnePlus common device tree](https://github.com/torvalds/linux/blob/master/arch/arm64/boot/dts/qcom/sdm845-oneplus-common.dtsi),
[Linux Enchilada device tree](https://github.com/torvalds/linux/blob/master/arch/arm64/boot/dts/qcom/sdm845-oneplus-enchilada.dts),
and [Fuchsia MAX98927 register definitions](https://fuchsia.googlesource.com/fuchsia/+/refs/heads/releases/canary-one-off/src/media/audio/drivers/codecs/max98927/max98927-registers.h).

## Historical finding before this implementation

The older `logs/181506-run.log.live` showed the HAL plug-in accepting writes, but
only QEMU virtio sound was enabled. There was no OnePlus 6 hardware playback sink.
That explained why successful writes did not produce physical sound. The new
backend addresses that missing path, with hardware verification still pending.

### Built artifacts

| Artifact | Bytes | SHA-256 |
| --- | ---: | --- |
| `hakios-kernel` | 16715296 | `f55cb4bba0d13025ca9efe63259f5fbfed1489d0229c5fc3241b3d2b39032089` |
| `userland/root.apfs` | 4194304 | `86e584f2f35b16d0747dc2068aba10455c658de6f9b5329b106e253ce63e789f` |
| `userland/flashboot.apfs` | 228978688 | `490736d60ce4f6396aec89bbe3715e22bf94414212ebe1fd4ad7d94b346649ac` |

The native root job and service were inspected in the final staging tree. All 13
loadable ADSP firmware segments were checked against this board's 26 MiB carveout
and their split-file lengths. Symbols for the new controls and stop hooks were
verified in the linked arm64 kernel. The phone was not rebooted, flashed or sent
these images during this task. The next boot needs the matching updated resident
flashboot image and small root image as well as this kernel; no system.apfs rewrite
is required for these additions.
