# GPU userland fixes — 20 December 2026

## Scope and baseline

The user reports that the current OpenGL compositor runs near 60 FPS consistently.
Metal performance and application compatibility remain the priorities. The current
kernel remains the known-good slpi10; this change does not rebuild or relink it.

The old `m2v-perf` field `commit-to-complete` includes software scheduling and
completion handling. Its reciprocal is not measured display FPS. The previous
29 ms / 129 ms figures describe an early cumulative snapshot in
`slpi10-pitch64-live1.log`, not the complete run or a controlled swipe benchmark.
They must not be used to claim a measured regression or improvement.

## Changes

### Metal-to-Vulkan synchronization

Source: `tools/mesa/hakios-drm/hakios.drm.c`.

Mesa's `vk_drm_syncobj_wait_many()` in
`xnu-deps/build/mesa/mesa-25.0.7/src/vulkan/runtime/vk_drm_syncobj.c`
distinguishes `VK_TIMEOUT` from `VK_ERROR_UNKNOWN` using `errno == ETIME`.
The HakiOS shim returned `-ETIME` without setting `errno`, so a legitimate poll
timeout could become a Vulkan error depending on an unrelated earlier error.
Timeout and invalid-handle/missing-submission exits now set the matching errno.

`WAIT_AVAILABLE` means the requested fence has been submitted. It now checks the
existing pending-fence list without polling the GPU. Ordinary completion waits
still poll/wait for completion. Availability does not advance the completed
timeline or discard pending fences.

Already completed timeline points no longer contribute a different pending fence
to the next blocking wait. This avoids an unnecessary wait for a dependency that
the caller has already satisfied. No GPU ordering or completion guarantee was
removed. The existing pending-queue timeout fix was preserved.

### OpenGL resource cleanup

Source: `userland/src/eagl.c`.

Failed context initialization now destroys a Mesa context that was created but
could not be made current, and releases the failed EAGL object. Destruction now
releases retained IOSurfaces, saved shader strings and the group-texture table,
after Mesa destroys its context and textures. These objects were previously leaked.

## Application compatibility finding

`inject.c:opengl_es()` loads `libhakios.gl.dylib` for backboardd. The bridge hooks
the compositor's private `initWithAPI:properties:` and function-table interface.
It does not implement a complete public application EAGL route: public context
creation/current-context dispatch, working sharegroups, drawable renderbuffer
storage and presentation still need integration. Its `sharegroup` accessor
currently returns nil, and ES 1 is unsupported.

Loading this bridge into arbitrary applications is therefore not a complete or
safe compatibility fix. No global injection or additional advertised API support
was enabled. Failed application names and their diagnostics are still needed to
identify which of these paths each application uses. Metal process selection is
also intentionally limited by `metal_process_selection.h`; it was not broadened.

## Validation and artifacts

- Regression test `tools/mesa/hakios-drm/tests/syncobj.c` reproduced the stale-errno
  bug before the patch (`errno == ETIME` failed).
- The tests pass normally and with AddressSanitizer/UndefinedBehaviorSanitizer.
  They cover queue overflow timeout preservation, ordinary and binary poll
  timeouts, invalid handles, available versus future timeline points, and the
  redundant dependency wait. Availability uses zero kernel calls; the two-object
  wait performs only the one required blocking wait.
- The edited OpenGL sources pass the ARM64 iOS 16.5 compiler syntax check.
- The DRM shim compiles for ARM64 iOS 16.5, and both test libraries link.
- `git diff --check` passes.

Run the host regression from `tools/mesa/hakios-drm`:

```sh
cc -std=gnu11 -Wall -Wextra -fsanitize=address,undefined \
  -I tests -I ../../../xnu-deps/build/mesa/mesa-25.0.7/include \
  -pthread tests/syncobj.c -o /tmp/hakios-syncobj-test
/tmp/hakios-syncobj-test
```

Separate ARM64 test libraries are in:

`/media/filip/BuildDrive/hakios-migration-build/gpu-userland-fixes-20261220/`

- `libvulkan_freedreno.dylib`: existing compiled Turnip objects, relinked with the
  updated DRM shim; includes the prior build's Mesa changes.
- `libhakios.gl.dylib`: updated EAGL bridge linked against the existing OSMesa.
- `build-commands.json`, `build.log`: exact commands and link results.

These are test libraries, not a ready-to-boot payload. No APFS image, kernel,
partition, or installed phone library was replaced. The cached Mesa source copy
was not changed; normal future builds must copy the canonical shim as
`tools/mk-mesa.sh` does. Existing uncommitted changes were retained.

## Remaining verification

No phone boot or frame-rate comparison was performed for this patch. A test
resident image should carry the two libraries with the known-good kernel. Compare
the same swipe/app workload and frame intervals against the working image before
promoting the libraries. Check context creation/destruction under real graphics
workloads, and exercise an identified failing OpenGL app. These fixes address
specific correctness and overhead defects; they do not prove Metal performance
parity or full OpenGL application support.
