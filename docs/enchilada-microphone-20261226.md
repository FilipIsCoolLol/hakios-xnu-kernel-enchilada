# Enchilada microphone on XNU 12377

The migrated WCD9340 driver is in `migration/xnu-12377/bsd/dev/board/enchilada_adsp845.c`. Use it with its adjacent `hakios.mic845.inc` and `mic845_qmi.h`.

## Local boot

From standard fastboot on the existing build machine, after a cold restart, run

```bash
bash ../hakios-migration-build/loader-test/mic-ios/boot.sh
```

This stages the existing GPU syncfix image, then the separate mic-ios/mic.bin kernel and startup image. UFS system, temporary /private/var. A reboot loses session changes. No partition flashing. The original boot helper and GPU payload remain unchanged. The local build directory contains build.py (audio object, kernel link and plug-in), package.py (requires orig.apfs from the Probe 8 payload) and test-periods.py.

## Signal path

- `enchilada_audio=1` starts audio through step 17. `adsp8_mic=1` enables the on-demand microphone service, 0 disables it. `enchilada_mic=1` is a separate optional power handshake at step 11. It selects the bus, requests power and releases it. No audio data is involved. Do not select standalone capture diagnostics.
- The previous request code never set the transaction that the receiver required. Both the probe and normal driver now use the validated request helper for SLIMbus service 0x301 version 1.
- The OxygenOS mixer handset route selects AMIC4 and ADC4. The FDT assigns AMIC4 to MIC BIAS1 at 1800 mV. Select this input before enabling ADC4. Avoid powering AMIC5 first. The route uses DEC0, SLIM TX0, channel 128, AFE 0x4001, ADM and ASM session 2. Playback keeps session 1.
- The driver checks the DSP period index, byte count, alignment and page bounds before copying into the ring. Normal iOS input skips diagnostic sample copying and level calculations. Pin restoration includes zero-valued settings.
- The startup image supplies /redwood/lib/HakiosAudio.driver. The input-only Codec becomes eligible as the default microphone when /dev/hakios-mic is readable. If the device appears after enumeration, the plug-in notifies the audio server. StartIO opens it and reports failures. The final StopIO closes it. Mono 48 kHz signed 16-bit. No changes to camera capture or Bluetooth audio.

## Verification limits

The first boot log first.log showed all three power responses valid, /dev/hakios-mic registered, speaker opened and SpringBoard running. Codec enumeration began before the device appeared. This prompted the delayed notification change. The startup image passed apfsck and readback of all 687 entries. Host tests cover QMI framing, malformed DSP responses, plug-in lifecycle and synthetic PCM with a short read.

No recording or listening test. A successful power handshake and iOS registration cannot establish actual sample delivery, sound quality, simultaneous playback and recording, or app-specific permission behavior. Camera audio uses a separate brokered path.

Final boot in live.log confirmed power release, speaker open, microphone device registration and “Codec input ready, HAL notification status 0”. Payload SHA-256 345acacf46c802b9fed77b886a41f1c1dd18e0f800dbda6e76a3348ff349ef0b.
