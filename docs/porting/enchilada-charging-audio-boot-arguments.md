# Enchilada charging and audio startup controls

Checked against source on 6 December 2026. Scope: the charging and bottom-speaker
update, not the existing GPU, radio, touch or UFS boot arguments.

## Normal boot

No additional charging or audio boot argument is required. With the matching new
`hakios-kernel`, `userland/root.apfs` and `userland/flashboot.apfs`, the launchd job
`com.hakios.enchilada-hardware` starts `/redwood/bin/enchilada_services` automatically.
Keep the existing boot arguments for the other drivers and persistent UFS root.

The job requests `kern.hakios.smb2_control=1` and
`kern.hakios.adsp845_start=1`. These are runtime sysctl controls, **not boot
arguments**. Charging is then governed by USB presence, valid gauge readings,
current limits and hardware/temperature protection. Audio requests stages 1–17
with DSP keep enabled and announcement pauses disabled. No diagnostic tone is
played during this normal startup.

The kernel alone does not start these services automatically: the updated root
image supplies the automatic startup job. An older kernel lacks its controls.
Do not add `adsp8` for normal automatic startup: an explicit value overrides the
audio start path and a diagnostic-only value can stop before iOS playback.

## Complete audio boot-argument list introduced by this port

| Argument | Default when using boot-argument startup | Purpose |
| --- | --- | --- |
| `adsp8=N` | No boot-argument request | Run audio stages 1 through N. `adsp8=217` means stage 17 plus keep enabled and is the manual equivalent of the normal service's requested stages. |
| `adsp8_wait=10` | 10 seconds | Wait for DSP startup/ready handshake. |
| `adsp8_listen=3` | 3 seconds | Collect QRTR service announcements during stage 10. |
| `adsp8_apr=15` | 15 seconds | Wait for APR/audio-service readiness during stage 11. Zero or above 600 falls back to 15. |
| `adsp8_pause=2200` | 2200 milliseconds | Pause around diagnostic stage announcements. The automatic root service uses zero. |
| `adsp8_keep=1` | Off for plain `adsp8=N` | Keep a successfully started DSP running. The automatic root service already requests keep. |
| `adsp8_cx=1` | Off | Request the optional CX proxy rail vote during DSP startup; release it at handover. Diagnostic option, not required by the normal request. |
| `adsp8_again=1` | Off | Permit restarting after a previous DSP shutdown was not acknowledged. Diagnostic override; a normal boot does not request it. |

The hundreds field of `adsp8` combines flags: add 100 for CX vote, 200 for keep,
400 for restart override, 800 to skip DSP startup and run independent amplifier
probes. For example, `adsp8=812` is the stage-12 amplifier probe without starting
the DSP. Stages above 17 are clamped to 17. Stage 16 by itself is an audible
diagnostic; when stage 17 follows it skips that tone. Avoid combining a diagnostic
boot request with an expectation that the root job will rerun/upgrade it later:
the driver starts once per kernel boot.

No new charging boot argument was added. The existing `bq27xxx` argument remains:
the gauge monitor defaults on, and `bq27xxx=0` disables it, including its charger
policy polling. It is not necessary to add `bq27xxx=1`. The 6T's `adsp8_bb` raw-RAM
black-box option is not implemented in the Enchilada port.

## Connection to iOS

Charging: the physical SMB2 state and bq27xxx measurements feed
`HakiosBatteryReport`, then the `IOPMPowerSource` service used by iOS powerd.
External power and charging state are published along with current, voltage,
capacity and temperature. The existing charging indicator therefore uses the
same iOS bridge; this update adds actual charger-control attempts behind it.

Audio: apps and system sounds go through mediaserverd and the existing HakiosAudio
CoreAudio plug-in. Its Speaker output writes PCM to `/dev/hakios-audio`; the new
SDM845 driver registers the playback sink, sends buffers through ASM/AFE to
Quaternary MI2S and the MAX98927 bottom speaker. The plug-in's volume and mute
controls are consumed by the driver. This update adds no microphone, receiver,
headset or Bluetooth audio backend.

These connections exist in the source and built images. **Physical charging and
audible playback on this new build remain unverified.** Accepted PCM writes,
a registered sink or a charge icon alone do not prove either result. The phone
was not booted or flashed during this check.

Diagnostics are written every 20 seconds to
`/private/var/hakios/charging-audio.log`. Audio stages and amplifier faults are
also exposed under `kern.hakios.adsp845_*`; charger policy and actual gauge
measurements are exposed under `kern.hakios.smb2_*` and `bq27xxx_*`.

Sources: `drivers/audio/hakios.adsp845.c`,
`drivers/power/hakios.enchilada_bq27xxx.c`, `drivers/power/hakios.battery.cpp`,
`userland/src/audio_plugin.c`, `userland/src/enchilada_services.c` and
`userland/com.hakios.enchilada-hardware.plist`.

## Follow-up from the 15:13 boot on 6 December

The attached `logs/151329-run.log.live.6` shows iOS wrote 98,304 audio frames,
the DSP returned periods without an error, and the MAX98927 was enabled and
reported no fault. The outgoing PCM peak was only 187/32767 because the driver
attenuated by 24 dB before its limiter. The owner heard no sound. The next
kernel uses 6 dB attenuation and sends the mono signal to both I2S slots;
the peak still cannot exceed -20 dBFS. This is a plausible correction, **not
yet a physical audio pass**.

The phone was not connected to a USB power source during that boot, so the log
cannot test charging. SpringBoard printed `battery: SOC=-1` once, but that
single lookup does not establish a fuel-gauge or charger failure: the next
root image prints gauge samples, net battery current, USB state and charger
read/write errors to the live console as well as the persistent
`/private/var/hakios/charging-audio.log`. With a charger connected, confirm
positive net current over several readings before declaring charging working.
