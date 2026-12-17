# Enchilada boot options and status, 11 December 2026

## Current observations

The owner reports charging and audio work, and Metal renders but is very unstable.
`logs/210911-run.log.live` contains a Metal-on-Vulkan run in backboardd with
rendering counters and missing shader-variant substitutions. This supports
partial operation, not stability or complete Metal support. The later
`logs/141608-run.log.live` uses the GL path: Mesa EAGL hooks initialize, Wi-Fi
starts, audio reaches stage 17, and the Procursus snapshot is restored before
userspace. This log does not prove a successful charger test or audible audio;
those results are the owner's report. Bluetooth HID and other functionality
have not been reverified here.

## Short options

The updated kernel understands these compact switches directly; the updated
root image understands `enchilada_ufs_boot=1`. `xl` retains the compact names
and adds only the loader's required compatibility options and selected defaults.
Both the new kernel and root image are required. The old expansion approach
overflowed the loader's 607-character command line and must not be used.
The U-Boot loader needs both `ufs=2` and `ufs_write=1` spelled out to expose
the persistent data volume; `xl` adds them for `enchilada_ufs_boot=1`.
The first compact boot omitted the latter and stopped safely before userspace
(`logs/161648-run.log.live`). This was corrected in the host-side `xl` helper;
the corrected boot still needs hardware verification.

| Option | Expansion |
| --- | --- |
| `enchilada_touch=1` | `enchilada_touch=1 enchilada_touch_steps=4` |
| `enchilada_gpu=1` | `adreno=B9A gpu=1 adreno_17_speed=7` |
| `enchilada_wifi=1` | `wifi=1 wifi_station=1` |
| `enchilada_bluetooth=1` | `bt=4 bt_after=45 bt_mac=00:07:74:21:90:39` |
| `enchilada_torch=1` | `torch=3` |
| `enchilada_ufs=1` | `ufs=2 ufs_native=1 ufs_write=1` |
| `enchilada_ufs_boot=1` | UFS settings above, plus `root_apfs=ufs_darwin var_hfs=ufs_darwin_data` |
| `enchilada_audio=1` | `adsp8_keep=1 adsp8=217 adsp8_ampkeep=1` |
| `enchilada_modem=1` | `modem=1 modem_step=10 modem_keep=1` |
| `gpu_render=GL` | `metal=0` |
| `gpu_render=MT` | `metal=1 metal_m2v=1` (experimental) |

Using the new aliases adds the previous CPU, button and backlight
defaults. `xl` adds the timer correction, persistence timeout and Wi-Fi MAC as
before. Explicit original options override defaults, e.g. `adreno_17_speed=5`.
An alias set to 0 adds nothing; it does not forcibly disable a feature already
enabled elsewhere. The legacy `enchilada_touch=1` alone remains unchanged.
The Bluetooth address is the one in the owner's prior command; use an explicit
`bt_mac=` if this is another phone. UFS boot still needs the resident
`flashboot.apfs` uploaded and the matching `root.apfs` supplied with the kernel.

Example after the loader has received `flashboot.apfs`:

```sh
DEVICE=enchilada XL_FIRMWARE=u-boot \
XL_CMDLINE='enchilada_touch=1 enchilada_gpu=1 enchilada_wifi=1 enchilada_bluetooth=1 enchilada_torch=1 enchilada_ufs_boot=1 enchilada_audio=1 enchilada_modem=1 gpu_render=GL' \
XL_SECS=99999999 XL_FOLLOW=10 XL_FOLLOW_KEEP=1 ./xl run
```

`gpu_render=MT` requests the experimental Metal-on-Vulkan bridge. `xl` also adds
the short `metal=1 metal_m2v=1` compatibility options used by existing
userspace libraries. It requires a
compatible Metal plug-in and its supporting libraries in the images; a flag
cannot add files to an older image. Its operation remains untested with the
new aliases.

## Driver placement

The flash-root build already puts large libraries under
`flashboot.apfs:/usr/local/redwood` and firmware under its `/fw`. The small
`root.apfs` still supplies init, jobs, links and some libraries. Kernel drivers
are compiled into `hakios-kernel` and cannot be placed in an APFS image instead.

Future userland drivers can be staged in `userland/flashboot-drivers/` before a
`FLASHBOOT=1` build. Its contents are copied into the resident image at
`/usr/local/redwood/lib/hakios-drivers/`; each driver still needs its own
compatible loader or service and any necessary registration. Staging a file
does not automatically start it. Existing driver locations are not migrated.
