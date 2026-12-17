# Enchilada Adreno 630 in iOS

## What was broken

The B9A kernel diagnostic successfully rendered and verified its cube, but its
`adreno=B9A` branch returned immediately after the diagnostic. It did not
publish the shared `HakiosGPU` IOKit service. The December 4 iOS log shows
`adreno=B9A` without `gpu=1`, then reports that no accelerated renderer was
available. The kernel now requests service publication after a passing B8,
B9, or B9A workload; B7 continues to publish from its existing service test.

The OpenGL ES port is already in this repository. `tools/mk-mesa.sh` builds
Mesa 25.0.7 with Freedreno and the local IOKit-backed libdrm adapter in
`tools/mesa/hakios-drm/`. `userland/build.sh GL=1` packages Mesa's
`libOSMesa.8.dylib` and `libhakios.gl.dylib`; `userland/src/inject.c` selects
that renderer when `HakiosGPU` is available. The OnePlus 6T port is useful as
a reference for the kernel backend, but its Adreno 630 initialization and
firmware path are not appropriate for Enchilada's different board resources.

## Kernel behavior

- `gpu=1` with no `adreno=` selector runs the validated Enchilada A630 setup
  through stage 17 and publishes `HakiosGPU` after the CP/SMMU proof passes.
- `gpu=1 adreno=B9A` runs the B9A cube diagnostic, then requests `HakiosGPU`
  publication only if the diagnostic succeeds.
- `adreno=B9A` without `gpu=1` also requests publication after a successful
  diagnostic, so the existing iOS GL injector can find the service.
- A failed GPU setup leaves the service unavailable so HakiOS can keep its
  software-rendering path.

The service uses the existing `HakiosGPU` user client and the Enchilada A630
backend hooks. Mesa reaches it through the checked-in IOKit-backed DRM shim.
No A635/A642L register profile or firmware is reused.

## Build and verification

Build the iOS root image with `GL=1`, the kernel with the Enchilada A630 and
shared GPU service enabled, and include Enchilada's matching `fw-gpu/` files.
For a normal acceleration attempt, use `gpu=1`. To include the known B9A
hardware check before exposing the service, use `gpu=1 adreno=B9A`.

The expected evidence is a kernel log line saying service registration was
requested, followed by `inject.c` loading `libhakios.gl.dylib` and successful
CoreAnimation context creation. A B9A cube PASS alone only verifies the
diagnostic draw; it does not prove iOS used the GPU. Check that the userland
image contains both libraries and that the logs show the service and renderer
messages before judging an iOS graphics run.

OpenGL ES application support depends on Mesa's Freedreno driver, the IOKit
service, buffer mapping and synchronization, and IOSurface import/presentation
all working together. The standalone cube does not test the complete iOS
graphics stack; the phone must still validate that integration.
