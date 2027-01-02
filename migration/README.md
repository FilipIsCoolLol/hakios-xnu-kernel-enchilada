# OnePlus 6 XNU migration

This branch captures the Enchilada port, its migrated XNU 12377.121.6 source, and the graphics, peripheral, service and power updates.

- `xnu-12377/`: complete migrated kernel working source, including GPU/display, UFS, radio, audio, charging, touch, sensors and experimental work. Original kernel licenses remain in that directory.
- The repository's existing `drivers/`, `userland/` and `tools/`: current custom port source and build scripts.
- `dependency-snapshots.json`: pinned AdrenoMetal/metal2vulkan revisions and cumulative patches. `tools/mk-m2v.sh` applies those patches to a fresh checkout. They include the old compatibility/bridge patches; do not apply the historical patches a second time.
- `mesa-snapshot.json`: Mesa archive provenance and any additional local source delta. The usual `tools/mesa/*.patch` sequence and canonical AIR/DRM sources reconstruct the working Mesa source.
- `probe7-build.json`: the object composition of the kernel used for the accepted phone test, original build command records and image hashes. Nonstandard object inputs have their hashes recorded. These records describe the existing build; they are not a portable build script.
- `GPU-STATUS.md`: measurements, user observations, accepted fix and test limitations.
- `boot-args.txt`: next boot profile, identical to the accepted GPU profile except for `torch=3` to enable the existing flashlight driver.

## OpenGL on the OnePlus 6

CoreAnimation uses the framebuffer driver's 60 Hz notifications with `ca_vbl=1`. The Enchilada hardware flip path schedules the fallback refresh timer without coalescing. The compositor batches its IOSurface blits before submission, and the scanout path waits for the GPU and display latch before reusing a buffer. The render and panel dimensions are unchanged.

The last timed swipe test captured 55 presentation intervals with a finger on the screen. The average was 57.1 FPS and the longest interval was 45.9 ms. The tester reported no long hitches and one slowdown while SpringBoard loaded. Bluetooth was tested separately with `bt_after=8`. The controller answered all six HCI checks, registered with iOS, and scanned before SpringBoard loaded.

From standard fastboot on the existing build machine, run `bash tools/boot-enchilada-migrated.sh opengl`. This profile boots iOS and `/private/var` from UFS. It packages the tested timer kernel with the previously tested eight-second Bluetooth profile and tracing off. The combined payload has not had a separate phone test.

The app compatibility bridge is built with `GL=1 APP_GLES_TARGETS=@ios-app` in a source userspace build. The app matcher covers installed app executables on the migrated kernel. SuperTuxKart launched successfully with the bridge.

## Peripheral updates

The migrated kernel includes the on-demand WCD9340 microphone, SMB2 charging updates, the three-position alert slider, and SLPI support for gyro and accelerometer samples. The accompanying userspace sources cover Audio HAL input, charging reporting, slider notifications for SpringBoard, and motion delivery through iOS HID. Motion support still needs validation across CoreMotion apps. Bluetooth bring-up and scanning were verified in the eight-second profile. Keyboard input and Bluetooth audio need separate validation.

## Camera on iOS 16.5

`cam=5` enables the rear IMX519 and front IMX371. Use a source userspace build with the Enchilada sensor and tuning files from your OxygenOS installation in `fw-camera/`. The build generates the camera tables with `tools/camsensor.py` and `tools/camtuning.py`. The startup image refreshes iOS's generated hardware cache when the camera device is present.

On the OnePlus 6, both previews ran, a photo saved, the Camera icon appeared on the Home Screen, and the tester used the video format controls in the app. Rear tap-to-focus works with a visible contrast sweep. The front lens is fixed-focus. Video recording still fails to save reliably on both cameras. The current bridge uses software HEVC and can time out while finalizing a movie.

This snapshot also includes display activity hints for CPU scaling and the updated OpenGL surface checks. The camera test payload used the existing UFS boot setup and resident image on slot A.

## Metal hardware result

The tested iOS UI renders with Metal through metal2vulkan → Turnip → Adreno 630, using the existing DPU display flipping. The user confirmed working App Library blur, responsive app transitions, the wallpaper appearing after startup and functioning sound. More demanding transitions still slow down. No constant 30/45/60 FPS guarantee or complete Metal API conformance is claimed.

The accepted GPU fix packages the current DRM shim instead of the stale library previously in the resident image. The shim reports fence timeouts correctly to Mesa and preserves availability/completion distinctions. Host sanitizer tests, the image readback check and on-phone Metal clear/copy/sharing tests passed.

The complete kernel source includes experimental changes beyond the exact mix of objects used in probe7. A clean rebuild of every source file in this snapshot has not been hardware-tested. Keep the known boot artifacts as the fallback; warm reruns of a second kernel have caused EDL crashes. Use a full reboot before starting another kernel.

## Boot from standard fastboot on the existing build machine

The tested power build combines UFS-backed user data, LTE, the Settings wallpaper gallery and load-based CPU scaling (`enchilada_cpu=1 cpueco=1`). The Lock Screen wallpaper shortcut is disabled.

```bash
cd /media/filip/BuildDrive/hakios-xnu-kernel
bash tools/boot-enchilada-migrated.sh
```

The helper expects the existing `../hakios-migration-build/loader-test/` artifacts. Set `HAKIOS_MIGRATION_BUILD` if that build directory lives elsewhere. Both modes load the loader, resident image, and kernel/startup payload into RAM. The Metal profile reads the existing iOS root from UFS and keeps `/private/var` in RAM, so its session changes disappear on reboot.

The next profile adds `torch=3`: the driver is linked, but the accepted GPU test omitted this argument and therefore did not expose `/dev/hakios-torch` to the iOS media bridge. The new argument profile was structurally verified but has not been booted in this session. The exact accepted fallback is `probe7-20261226/payload-probe7.bin` with `gpu-cadence-20261226/flashboot-syncfix.apfs`.

A fresh clone includes the source, provenance and [Enchilada prebuilts](../prebuilt/enchilada-12377.md). Supply your own system image, firmware and local boot artifacts through the existing build workflow.
