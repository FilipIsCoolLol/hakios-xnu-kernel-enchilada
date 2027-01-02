# OnePlus 6 XNU 12377 prebuilts

- `hakios-kernel-enchilada-12377` is the ARM64 kernel extracted from the tested `services-ios16-power-scaling.bin` payload. It uses the iOS 16 IOSurface metadata layout and enables CPU load scaling with `cpueco=1`.
- `loader-enchilada-placeholder.efi` is the loader built from this tree using `mkidentity.sh --placeholder`. An iOS boot needs a local loader built from your own IPSW.

Run `sha256sum -c enchilada-12377.SHA256SUMS` from this directory. The kernel came from an incremental link of the tested objects. The source tree also includes experimental driver changes that need a separate full-build hardware check.
