# OnePlus 6 XNU migration

This branch captures the current Enchilada port, its migrated XNU 12377.121.6 source and the local Metal/Vulkan dependency changes as of 26 December 2026.

- `xnu-12377/`: complete migrated kernel working source, including GPU/display, UFS, radio, audio, charging, touch, sensors and experimental work. Original kernel licenses remain in that directory.
- The repository's existing `drivers/`, `userland/` and `tools/`: current custom port source and build scripts.
- `dependency-snapshots.json`: pinned AdrenoMetal/metal2vulkan revisions and cumulative patches. `tools/mk-m2v.sh` applies those patches to a fresh checkout. They include the old compatibility/bridge patches; do not apply the historical patches a second time.
- `mesa-snapshot.json`: Mesa archive provenance and any additional local source delta. The usual `tools/mesa/*.patch` sequence and canonical AIR/DRM sources reconstruct the working Mesa source.
- `probe7-build.json`: the object composition of the kernel used for the accepted phone test, original build command records and image hashes. Nonstandard object inputs have their hashes recorded. These records describe the existing build; they are not a portable build script.
- `GPU-STATUS.md`: measurements, user observations, accepted fix and test limitations.
- `boot-args.txt`: next boot profile, identical to the accepted GPU profile except for `torch=3` to enable the existing flashlight driver.

## Current hardware result

The tested iOS UI renders with Metal through metal2vulkan → Turnip → Adreno 630, using the existing DPU display flipping. The user confirmed working App Library blur, responsive app transitions, the wallpaper appearing after startup and functioning sound. More demanding transitions still slow down. No constant 30/45/60 FPS guarantee or complete Metal API conformance is claimed.

The accepted GPU fix packages the current DRM shim instead of the stale library previously in the resident image. The shim reports fence timeouts correctly to Mesa and preserves availability/completion distinctions. Host sanitizer tests, the image readback check and on-phone Metal clear/copy/sharing tests passed.

The complete kernel source includes experimental changes beyond the exact mix of objects used in probe7. A clean rebuild of every source file in this snapshot has not been hardware-tested. Keep the known boot artifacts as the fallback; warm reruns of a second kernel have caused EDL crashes. Use a full reboot before starting another kernel.

## Boot from standard fastboot on the existing build machine

```bash
cd /media/filip/BuildDrive/hakios-xnu-kernel
bash tools/boot-enchilada-migrated.sh
```

The helper expects the existing `../hakios-migration-build/loader-test/` artifacts; `HAKIOS_MIGRATION_BUILD` can name that build directory elsewhere. It loads the loader, resident image and kernel/startup payload into RAM. It does not flash partitions. This profile reads the existing iOS root from UFS and keeps `/private/var` in RAM, so this session's changes disappear on reboot.

The next profile adds `torch=3`: the driver is linked, but the accepted GPU test omitted this argument and therefore did not expose `/dev/hakios-torch` to the iOS media bridge. The new argument profile was structurally verified but has not been booted in this session. The exact accepted fallback is `probe7-20261226/payload-probe7.bin` with `gpu-cadence-20261226/flashboot-syncfix.apfs`.

A fresh clone contains source and provenance, not the local Apple system images, extracted firmware directories, SDKs, compiled boot images, credentials or raw phone logs. Those remain local and must be supplied through the existing build workflow. Publishing this branch did not rebuild iOS, flash the phone or replace the current running session.
