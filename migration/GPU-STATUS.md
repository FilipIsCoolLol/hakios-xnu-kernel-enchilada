# GPU continuation — 26 December 2026

## Accepted phone boot

The user accepted the normal-timer, corrected-fence boot as usable: app opening and closing felt quick, the App Library's Metal blur rendered, the wallpaper appeared after a delay, and the App Library's transition remained slower. They subsequently confirmed sound works; the startup sound alone did not play. Audio was not changed in this GPU task.

This establishes a working Metal compositor in the tested UI. It does not establish complete Metal API compatibility or a sustained 30/45/60 FPS minimum. Early moving samples reached approximately 33–55 FPS (one short 58.5 sample); more demanding activity later included approximately 16–29 FPS. The retained per-second samples are `syncfix-live.frames.jsonl`. Idle 100 ms commits alone are not evidence of an animation frame-rate limit.

The log records 1,654 completed command buffers with zero command-buffer failures at the final status sample. No `DRM_IOCTL_SYNCOBJ_WAIT failed` message was found in the completed capture. Hardware display flips reached 1,025 with zero latch timeouts; the log reported about 2.9 ms to compose/copy and 9.4 ms waiting for the controller at that point. The on-phone `m2v_test` passed GPU clears, texture copies and CPU/GPU sharing checks. The framebuffer counts are software observations, not an optical measurement of panel refresh.

## Actual fix

`tools/mesa/hakios-drm/hakios.drm.c` already had the source corrections for syncobj availability, completion, pending queues, and setting `errno` on wait failure. However, the library in the December 25 resident image was stale: disassembly showed timeout returns without writing `errno`. This caused Mesa to classify an ordinary timeout as an unknown Vulkan error.

Built the canonical DRM shim separately and relinked Turnip using the existing other objects. `turnip-commands.json` records those exact commands. Disassembly of the resulting library confirms the timeout path stores Darwin `ETIME` (101) and bad-handle paths store `EINVAL`. No completion was fabricated and the GPU's completion waits remain enforced. The canonical `tests/syncobj.c` passed with AddressSanitizer and UndefinedBehaviorSanitizer.

Extracted the original resident image, preserving every entry's mode, owner, group, symlink target and content in the reconstruction manifest. Checked that no additional extended attributes needed carrying. Replaced only `/usr/local/redwood/lib/libvulkan_freedreno.dylib`. `flashboot-syncfix.apfs` passed apfsck and complete 7,672-entry readback; comparison with the original confirms that this library is the only file-content change. Original images remain in place.

Build maintenance: `tools/mk-turnip.sh` now copies changed canonical DRM source/header inputs into Mesa before its incremental build. `userland/build.sh` now invokes that incremental build for `TURNIP=1`, instead of trusting an existing library indefinitely.

## Exact accepted inputs

- Loader: `/media/filip/BuildDrive/hakios-migration-build/loader-test/enchilada-12377-ramboot.img`.
- Payload: `/media/filip/BuildDrive/hakios-migration-build/loader-test/probe7-20261226/payload-probe7.bin`; SHA256 `53bf110e0ecfe69326e0b75758e21f0c9291ab08fe687df81be036e22cc9edcf`.
- Kernel within that payload: the existing probe7 kernel, unchanged.
- Resident image: `flashboot-syncfix.apfs` in this directory.
- Boot log: `syncfix-live.log`.

`boot-metal.sh` starts this exact combination from standard fastboot. It uploads files to RAM and starts the kernel. `/private/var` uses the existing RAM profile, so this session's changes disappear on reboot. No UFS partition was flashed, formatted, or repartitioned. Render resolution and layout were preserved at 1125×2436; the existing display controller scales to the physical panel.

## Other experiments

- `payload-vbl.bin` added `ca_vbl=1 touch_lat=1` to probe7. The injection log confirms the option was read, but the capture ended with no rendered frames while pipelines were still compiling. The normal-timer control also took several minutes to reach its first frame, so this does **not** isolate the timer option as the cause. The accepted boot does not include it.
- `payload-async.bin` only enables the existing `fb_hw_async=1` option. Prepared and structurally checked, **not booted**. Do not present it as a tested improvement.

GPU tests and the phone log collector were stopped after the user's acceptance. Leave the accepted phone session running. No broader driver or audio work is part of this result.
