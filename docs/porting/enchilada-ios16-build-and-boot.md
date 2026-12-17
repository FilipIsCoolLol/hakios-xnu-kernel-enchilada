# HakiOS on OnePlus 6: build and boot iOS 16.5

## Important: firmware compatibility and redistribution

**This is an experimental, device-specific port. Bluetooth, Wi-Fi, GPU acceleration, modem, audio, cameras and other hardware may fail or behave differently if firmware is missing, incompatible, or taken from another device or software revision.** For reproducible results, use compatible firmware obtained lawfully from **your own OnePlus 6** and follow the relevant device-port documentation to prepare it. A feature working in one developer's boot log does not guarantee it works in a different setup.

The Adreno 630 development build uses generated C includes for **GMU, SQE and ZAP firmware** (`hakios.a630.gmu.inc`, `hakios.a630.sqe.inc`, `hakios.a630.zap.inc`). These contain firmware bytes, not just ordinary driver source. Any distribution of them must comply with the applicable copyright and firmware licenses. **This compatibility warning does not grant redistribution permission.** If the files are unavailable or cannot lawfully be redistributed, generate the required includes locally from lawfully obtained, matching firmware rather than treating the files in a third-party checkout as authoritative.

---

**Device:** OnePlus 6 (`enchilada`), Snapdragon 845, Adreno 630
**Kernel:** Darwin 22.5.0 / XNU `xnu-8796.121.2`
**Status:** OnePlus 6 developer-port notes, tested on one device on 4 December 2026
**Boot methods:** resident APFS system image in RAM, or Darwin root volume on UFS
**GPU:** B9A is a verified **kernel diagnostic** (256 × 256 depth-tested rotating cube); it does **not** make iOS Metal/CoreAnimation accelerated.

This guide documents a **specific working developer checkout**. A clean clone of the upstream repository may not include the local OnePlus 6 port and its B9A changes until they have been published. The default upstream branch is `common`; the historical phone/`xl` tree used here is on **`main`**. Do not mix instructions from these two branches.

**Reference repository:** https://github.com/oosexgang/hakios-xnu-kernel/tree/main

## 1. Prerequisites

- Linux x86-64 build PC. This procedure was exercised on Debian-based Linux.
- Unlocked OnePlus 6 with working USB `adb` and `fastboot` access.
- Device-specific `devices/enchilada/` port, U-Boot support, GPU source, and UFS source from your working branch/checkout.
- HakiOS source, compatible XNU build dependencies, host C/C++ toolchain, Python 3, and enough free disk space.
- A **user-supplied, lawfully obtained** iOS 16.5 IPSW matching the iPhone10,3/iPhone10,6 (Darwin build 20F66) userland expected by this port. Neither the IPSW nor extracted Apple files are distributed with this guide.
- To boot from UFS, a **previously provisioned** `darwin` partition containing the compatible APFS root and cryptexes, plus an HFS+ data volume if `/private/var` persistence is desired.

Check the machine and device:

```bash
cd /path/to/hakios-xnu-kernel
make doctor
adb devices
fastboot --version
```

For **a fresh checkout**, choose the tree matching the port, not the upstream default `common` branch:

```bash
git clone --branch main https://github.com/oosexgang/hakios-xnu-kernel.git
cd hakios-xnu-kernel
# Then obtain/apply the unpublished enchilada port and your verified changes.
# A new upstream clone by itself is NOT the same as the verified local checkout.
```

If you already have the known-working checkout, **do not re-clone or regenerate its configuration** just to follow this guide.

## 2. Verify the device configuration

Before building, make sure that the real OnePlus 6 device fragment **and** the active `.config` both enable UFS. This was the missing setting in the first B9A/iOS combined boot attempt.

```bash
cd /path/to/hakios-xnu-kernel
grep -nE 'CONFIG_HAKIOS_(UFS|A630|GPUSERVICE)|CONFIG_UFS=' \
  .config devices/enchilada/configs/enchilada.config
```

The working combination includes:

```ini
CONFIG_HAKIOS_UFS=y
CONFIG_HAKIOS_A630=y
CONFIG_HAKIOS_GPUSERVICE=y
CONFIG_UFS=2
```

The `CONFIG_UFS=2` value is a **boot-argument default**, not a substitute for compiling in `CONFIG_HAKIOS_UFS=y`.

If either file contains `# CONFIG_HAKIOS_UFS is not set`, the following narrowly scoped replacement enables the driver without changing the existing GPU configuration:

```bash
sed -i \
  's/^# CONFIG_HAKIOS_UFS is not set$/CONFIG_HAKIOS_UFS=y/' \
  .config devices/enchilada/configs/enchilada.config
```

On an already working tree, keep other local options. `make enchilada_defconfig`, if available in your branch, may **replace** `.config`; run it only when intentionally regenerating a configuration from scratch.

## 3. Build the kernel and GPU fixture

If you are building the B9A development branch with its generated GPU fixture:

```bash
make -C hakios-metal a630-beta-fixture
make kernel
```

`make kernel` performs the port's XNU build and driver synchronization using the repository's build scripts. The output is `./hakios-kernel`. The first build may also set up XNU source and its toolchain dependencies.

Verify the kernel contains the B9A diagnostic string:

```bash
strings hakios-kernel | grep -F 'B9A PASS:'
```

Expected compiled-in string:

```text
a630: B9A PASS: 256x256 depth-tested rotating cube, 16 frames and readback
```

This **only verifies that the string is linked**. Physical GPU success is established by `B9A PASS` in an actual USB run log.

For a repository release or pull request, also run:

```bash
python3 tools/drivers-check.py
python3 tools/hakios-config-test.py
python3 tools/provenance-check.py
```

`provenance-check.py` is especially important before publishing. Do not commit extracted Apple userland, device firmware, signed blobs, or generated local images.

## 4. Build the loader and iOS userland images

From your **own** iOS 16.5 IPSW, extract the userland expected by the HakiOS scripts:

```bash
sysimage/unpack.sh /path/to/your/iPhone10,3_iOS16.5_Restore.ipsw
make loader
```

The loader identity is generated from your own IPSW. Do not commit `xnuloader/identity.h` or the unpacked IPSW contents.

For the RAM-boot image set:

```bash
REST=1 userland/build.sh
ls -lh userland/root.apfs userland/system.apfs xnuloader/loader.efi
```

`root.apfs` is the small HakiOS diagnostic/init image sent with the kernel. `system.apfs` is the larger resident image containing the selected Darwin userland. Image generation needs the IPSW already extracted.

The following instructions use **HakiOS U-Boot**, as on the verified OnePlus 6. The loader also supports a Silicium UEFI path, but you would need a working device-specific build for that instead.

```bash
# Only necessary if you do not already have a compatible built U-Boot:
make u-boot DEVICE=enchilada
```

## 5. RAM boot: iOS 16.5 root in memory

This path does **not** require a Darwin UFS partition. It sends `system.apfs` to the phone's RAM and uses the small `root.apfs` alongside the kernel.

```bash
# Enter HakiOS's resident USB loader (nothing is flashed).
DEVICE=enchilada XL_FIRMWARE=u-boot ./xl enter

# Upload the large APFS image once per loader session.
DEVICE=enchilada XL_FIRMWARE=u-boot ./xl ramdisk userland/system.apfs

# Run XNU and Darwin userland. Note that XL_SECS and XL_FOLLOW are distinct variables.
DEVICE=enchilada \
XL_FIRMWARE=u-boot \
XL_RAMDISK=userland/root.apfs \
XL_CMDLINE='-v bootcpu=7 cpus=6 debug=0x8 loader_silence_after=120 -enable_kprintf_spam systrace=0 buttons=1 buttons_steps=5 enchilada_touch=1 enchilada_touch_steps=4 bt=4 bt_after=45 bt_mac=00:07:74:21:90:39 ufs=2 ufs_native=1' \
XL_SECS=240 \
XL_FOLLOW=2 \
./xl run
```

Expected milestones include XNU initializing, Redwood `init`, Darwin `launchd`, BackBoard, and SpringBoard. Features vary by driver and configuration. Ramdisk-based `/private/var` is not guaranteed to persist across reboots.

To inspect the loader or return to Android:

```bash
./xl state
./xl log
DEVICE=enchilada XL_FIRMWARE=u-boot ./xl reboot
```

`./xl run` stores timestamped logs in `logs/` and normally updates `logs/last.log`.

## 6. UFS boot: iOS 16.5 root on the `darwin` partition

**Only use this route if the `darwin` partition has already been provisioned and verified for this specific OnePlus 6.** The commands below do not create, resize, format, repartition, or flash any storage. The existing partition is not an ordinary Android partition.

Unlike RAM boot, flash-root boot uses the Darwin APFS volume already on UFS. `flashboot.apfs` is the small resident boot image, and `/private/var` can be mounted from the preexisting HFS+ data volume.

### 6.1 Build the correct flash-root image

If the OS and App cryptexes have already been placed on the `darwin` partition, use:

```bash
CRYPTEXES=flash FLASHBOOT=1 REST=1 userland/build.sh
ls -lh userland/flashboot.apfs userland/root.apfs
```

`FLASHBOOT=1` also changes the job manifest in `root.apfs` to match the *full Darwin root volume*. Before switching back to RAM boot, rebuild its RAM version with `REST=1 userland/build.sh`.

For the Enchilada graphics and radio setup, keep `GL=1 BT=1 MODEM=1 REST=1` enabled when rebuilding. With the local cross compiler installed, this command recompiles the small startup programs while reusing the existing dynamic libraries:

```bash
DEVICE=enchilada THEOS=/media/filip/BuildDrive/theos-hakios \
PREBUILT=1 REBUILD_BOOTSTRAP=1 REST=1 GL=1 BT=1 MODEM=1 SSH=1 \
FLASHBOOT=1 CRYPTEXES=flash CHECK=1 userland/build.sh
```

On 5 December, `logs/221938-run.log.live` mounted the UFS root and both cryptexes, exposed 32 staged apps, and passed B9A, but stopped at `/sbin/launchd.darwin: No such file or directory`. The packaged `init` came from the old prebuilt release. A clean Apple root uses `/sbin/launchd`; the current source selects that path for UFS boot. Rebuild and upload the new `root.apfs` and `flashboot.apfs` together in a fresh loader session. Another Darwin partition erase is not needed for this startup-image repair.

The flash-root recipe now puts the large graphics libraries in `flashboot.apfs` at `/usr/local/redwood`, and `init` binds that directory onto the UFS root before launching iOS. `BT=1` stages `crbtfw21.tlv` and `crnv21.bin` into both startup images, as well as `system.apfs` when explicitly rebuilt. This fixes missing packaging; actual iOS acceleration, Bluetooth operation, Wi-Fi association, and the HFS+ data mount still require checking the next phone boot. This repair does not rebuild or enable the sound driver.

**Observed after that repair:** `logs/223106-run.log.live` records the HFS+ data mount, the launch handoff to `/sbin/launchd`, SpringBoard running, an OpenGL ES 3.2 Mesa FD630 context, and an accelerated renderer. The user confirmed the home screen, brightness control, Wi-Fi connectivity through the hotspot, and the torch (with a delay). Bluetooth firmware loads and pairing partly works, but `bluetoothd` repeatedly aborts and keyboard input was not working. Preserve those distinctions when reporting support.

**Sileo and SSH update, 6 December:** The phone at `192.168.255.25` responded on the hotspot, but refused TCP connections to ports 22 and 2222. The old job list started neither SSH nor the existing bootstrap-preparation script. The rebuilt startup images add `com.hakios.bootstrap` to run `/var/jb/prep.sh` (including bounded application-registration retries) and, with `SSH=1`, `com.hakios.sshd` to run OpenSSH automatically. Registration now checks both uicache's exit status and its error output before reporting success.

`SSH=1` requires the existing OpenSSH/SFTP binaries in the local `jb/` prefix and the local SSH host key. It enables password and public-key access on ports 22 and 2222, and SFTP for file transfer. The requested development password is lowercase `alpine` for `root` and `mobile`; override `SSH_PASSWORD` when building to choose another. Only salted SHA-512 crypt hashes are written into the staged prefix's `master.passwd`. Init generates the prefix's user database before launchd starts SSH. The source prefix's account file is not modified. `SHARE=1` omits the required local key, so it cannot be combined with this SSH recipe.

The 6 December build used the command above with `CHECK=1`. Both images passed apfsck and complete file readback using the kernel APFS reader. All old launch jobs, the existing kernel, graphics bridges and library, and GPU/Bluetooth/modem/WLAN firmware were compared and retained. Host tests verified lowercase password hashes, startup jobs, launch-path selection, and SSH configuration syntax. Those checks do not establish that Sileo appears or SSH authentication works on the next phone boot; inspect `prep.sh: ... registered`, `Server listening on ... port 22`, and an actual SSH/SFTP session before marking those as device-verified. The port currently grafts its writable package prefix afresh each boot; retaining newly installed packages across boots is separate work.

**Next hardware result:** `logs/074135-run.log.live` confirms `prep.sh: Sileo.app registered from /var/jb/Applications/Sileo.app (try 1)`. It identifies the phone at `192.168.255.104`; both SSH ports refused connections because sshd exited with `Privilege separation user sshd does not exist`. This OpenSSH executable expects the name `sshd`, but the prefix only supplied `_sshd` (UID/GID 75). `mkssh.py` now adds a locked, non-login `sshd` alias for that same unprivileged identity in the staged prefix; it retains `_sshd`, the root/mobile passwords, and privilege separation. The rebuilt images passed the filesystem checks and account regression tests. SSH startup and actual authentication must be rechecked after loading this corrected image.

**SSH and application tests later on 6 December:** `logs/074856-run.log.live` shows listeners on 22 and 2222, successful SSH authentication, and Sileo registration. The phone obtained `192.168.255.252`; do not assume that earlier DHCP addresses remain current. A root SSH session and SFTP transfer were verified from the laptop. NewTerm 3 Beta (`ws.hbang.newterm3`, `3.0~beta1`, rootless arm64) was downloaded from the official Chariz repository, checked against its package SHA-256, installed through apt without changing other packages, and registered. The user's complete `/home/filip/Downloads/TrollStore.app` bundle was copied to `/var/jb/Applications/TrollStore.app` and registered; its IPA-install features have not been verified on this port.

NewTerm initially showed `Session ended`. OpenPAM's module-path check rejected the group-writable `/private/preboot` parent (`0775`), returning `EPERM`; login consequently failed during `pam_start`. NewTerm's mobile login also uses the `login.term` policy and loads fallback facilities from `other`, so changing only the `login` policy was insufficient. For the running boot, the same PAM modules were materialized as root-owned `0755` files under `/private/var/hakios-pam`, and the prefix's PAM policies were rewritten from their pristine templates to reference those module paths. Authentication, account, and session rules were retained. No permission-verification feature was disabled. Tests passed for the exact mobile → setuid login → NewTermLoginHelper → zsh chain; the NewTerm process was then observed with a live UID-501 shell, and the user reached zsh's first-run configuration menu.

For subsequent image builds, `build.sh` now makes the `flashboot` volume root `0755` before packaging, fixing the offending parent permissions at their source. That source fix has not yet been boot-tested in a new image; the current boot uses the live PAM-path repair. No image rebuild or phone reboot was performed for this live NewTerm repair. NewTerm and TrollStore were installed into the currently grafted package prefix and need inclusion in future startup-image inputs to survive its recreation at boot. Temporary diagnostic injection was removed and the original graphics/Bluetooth injection list restored; diagnostic executables were removed from the phone.

**SnowBoard theme picker, 6 December:** The rootless SnowBoard application (`com.spark.snowboardapplication`, executable `SnowBoard`) crashed at Select Theme even though icon radius and label tweaks worked in SpringBoard. An app-only trace captured `NSInvalidArgumentException`, `-[NSPlaceholderString initWithFormat:locale:arguments:]: nil argument`, in SnowboardPrefs at offset `0x102a0`. Its `ICONS_EXTENSIONS` format comes from `SnowBoardLocalisation`, a class provided by SnowBoardBase through the Snowboard tweak library. The class was absent from the standalone application because this port injects tweaks only into selected processes.

Loading `/var/jb/Library/MobileSubstrate/DynamicLibraries/Snowboard.dylib` into executable `SnowBoard` before launch restores that class and its `%d icons, %d extensions` format. This app-specific entry is now in the build's default `INJECT` list and staged `root/etc/inject.conf`. Runtime verification opened `SnowBoardThemeSelectorViewController` without an exception; the user enabled Solid Glass 26 and confirmed the icons changed. The temporary auto-picker and diagnostic injection were removed afterward. No kernel, GPU library, APFS image, or UFS system contents were rebuilt or flashed for this repair. The current boot uses the live `kern.exec_inject` entry; the saved configuration takes effect in a future startup-image build, which also needs the installed SnowBoard/theme packages in its prefix inputs.

**Procursus persistence implementation:** see [Procursus persistence](procursus-persistence.md) for snapshot ordering, package hooks, controlled-return saving, build parameters and the pending two-boot hardware validation. New init restores the writable prefix from the existing HFS+ data volume before userspace starts; it no longer discards that prefix on each flash-root boot.

### 6.2 Verify the UFS driver is built in

```bash
grep -n '^CONFIG_HAKIOS_UFS=y' .config devices/enchilada/configs/enchilada.config
make kernel
```

On the phone, a kernel log should list `ufs` among its built-in drivers and the successful boot should create `/dev/ufs_darwin`. When `ufs_write=1` is enabled and a valid data region is present, `/dev/ufs_darwin_data` can also be available.

### 6.3 Boot from the existing Darwin volume

```bash
DEVICE=enchilada XL_FIRMWARE=u-boot ./xl enter
DEVICE=enchilada XL_FIRMWARE=u-boot ./xl ramdisk userland/flashboot.apfs

DEVICE=enchilada \
XL_FIRMWARE=u-boot \
XL_RAMDISK=userland/root.apfs \
XL_CMDLINE='-v bootcpu=7 cpus=6 debug=0x8 loader_silence_after=120 -enable_kprintf_spam systrace=0 buttons=1 buttons_steps=5 enchilada_touch=1 enchilada_touch_steps=4 bt=4 bt_after=45 bt_mac=00:07:74:21:90:39 ufs=2 ufs_native=1 ufs_write=1 root_apfs=ufs_darwin var_hfs=ufs_darwin_data' \
XL_SECS=240 \
XL_FOLLOW=2 \
./xl run
```

This is the **known-working boot-argument pattern** from the December 4 OnePlus 6 boot logs. `ufs_write=1` authorizes writes in the loader's designated Darwin region; do not use it with an unverified layout. `root_apfs=ufs_darwin` directs Redwood init to mount Darwin's root from UFS, and `var_hfs=ufs_darwin_data` directs it to mount the persistent data volume.

For read-only root-mount diagnosis, omit `ufs_write=1` and `var_hfs=ufs_darwin_data` and expect `/private/var` to use a RAM fallback, if available. The read-only Darwin root can still be tested with `root_apfs=ufs_darwin`.

Look for the following in the run log:

```text
=== init: process 1, started as /redwood/sbin/init ===
-- the Darwin root volume on /dev/ufs_darwin as the root --
... mounted ...
... /sbin/launchd ...
... SpringBoard ...
```

If instead you see `mount /dev/ufs_darwin: No such file or directory`, confirm **both** `.config` and `devices/enchilada/configs/enchilada.config` enable `CONFIG_HAKIOS_UFS=y`, then rebuild the kernel. On 4 December, that exact missing option prevented the kernel from creating the UFS nodes, even while the loader could still list the physical `darwin` partition.

## 7. Optional standalone B9A GPU test

With the working B9A source/fixture and kernel, launch the **diagnostic** boot argument:

```text
adreno=B9A
```

The GPU test renders a 256 × 256 rotating, six-faced cube with Depth32Float, hardware `LESS` depth comparison, buffer/cache synchronization, and sampled readback. A hardware log on 4 December 2026 reported 16 successful frames and:

```text
a630: B9A PASS: 256x256 depth-tested rotating cube, 16 frames and readback
```

This is **not** a Metal/OpenGL/CoreAnimation driver. The iOS flash-root boot may launch `launchd` and SpringBoard without running the standalone beta diagnostic. Do not treat a missing `B9A PASS` in a normal iOS boot as proof that the OS failed, and do not claim iOS GPU acceleration based on this test alone.

## 8. Verify persistent UFS writes

In the running iOS Freeform application, create a small document, change its content, close the app, and reboot. If the exact changes survive the next UFS boot, this is practical evidence that application data was written to and recovered from persistent storage. It is not a full filesystem integrity test. Retain the USB run logs for the write-enabled boot and the next boot.

For kernel and loader evidence:

```bash
# A successful UFS write-enabled run reports the loader's write totals.
grep -Ei 'ufs:.*(write|darwin)|mount.*ufs_darwin|B9A PASS|SpringBoard' logs/last.log
```

## 9. Preserve a known-good build before more changes

```bash
cd /path/to/hakios-xnu-kernel
backup="$HOME/hakios-backups/enchilada-verified-$(date +%Y%m%d-%H%M%S)"
mkdir -p "$backup"
cp -a hakios-kernel .config "$backup/"
tar -czf "$backup/working-sources.tar.gz" \
  devices/enchilada/configs/enchilada.config \
  drivers/gpu/hakios.a630.c \
  drivers/gpu/hakios.a630.beta.inc \
  drivers/gpu/hakios.a630.beta-fixture.inc \
  hakios-metal/tools/a630-beta-fixture.cpp \
  hakios-metal/tools/a630-beta-scene.hpp
(cd "$backup" && sha256sum hakios-kernel .config working-sources.tar.gz > SHA256SUMS)
echo "$backup"
```

Keep the run logs and a second backup on another drive. The archive is a *local* backup; it may contain proprietary material from your device and must not automatically be published.

## 10. Publish source changes to GitHub (not the Apple images)

**Important:** The upstream `main` branch already contains a general UFS driver (`drivers/storage/hakios.ufs.c`). Your contribution includes enabling and validating it for the **OnePlus 6**, plus any local driver adaptations and new GPU work. A driver existing upstream does not mean the OnePlus 6 configuration has been enabled upstream.

```bash
cd /path/to/hakios-xnu-kernel
git remote -v
git status --short

# Create a branch without overwriting any of your existing work.
git switch -c enchilada-ufs-b9a-20261204

# Stage known source/config/doc files, not a whole working directory.
git add devices/enchilada/configs/enchilada.config \
        drivers/storage/hakios.ufs.c \
        drivers/storage/hakios.ufshc.c \
        drivers/storage/hakios.ufshc.h \
        drivers/storage/conf \
        drivers/gpu/conf \
        drivers/gpu/hakios.a630.c \
        drivers/gpu/hakios.a630.beta.inc \
        drivers/gpu/hakios.a630.beta-fixture.inc \
        drivers/gpu/hakios.a630.beta-memory.h \
        drivers/gpu/hakios.a630.beta-service.inc \
        hakios-metal/tools/a630-beta-fixture.cpp \
        hakios-metal/tools/a630-beta-scene.hpp \
        docs/porting/enchilada-ios16-build-and-boot.md

# Inspect the actual staged changes before committing.
git diff --cached --check
git diff --cached --stat
git diff --cached --name-status
```

The GPU source may require more `hakios.a630.alpha*.inc` files or changes to `drivers/map` and other drivers. Check the `#include "hakios.a630..."` references and stage only the required files *after reviewing each for embedded firmware or generated blobs*. Never blindly `git add .`, especially in this checkout, which contains many `*.bak`, firmware, IPSW, logs, images and build outputs.

After you have confirmed the staged diff contains **all** necessary source changes and no private/vendor/Apple data:

```bash
git commit -m "enchilada: enable UFS boot and document iOS 16.5; add A630 B9A diagnostics"

# Push to a repository you actually have write access to.
git push -u origin enchilada-ufs-b9a-20261204
```

If `origin` points to `oosexgang/hakios-xnu-kernel` and you lack push permission, fork it with GitHub CLI and push to your fork instead:

```bash
gh auth login
gh repo fork oosexgang/hakios-xnu-kernel --clone=false
GH_USER="$(gh api user --jq '.login')"
git remote add myfork "https://github.com/$GH_USER/hakios-xnu-kernel.git"
git push -u myfork enchilada-ufs-b9a-20261204
# Open a pull request from your fork to upstream main:
gh pr create --repo oosexgang/hakios-xnu-kernel \
  --base main --head "$GH_USER:enchilada-ufs-b9a-20261204" \
  --title "enchilada: UFS boot and B9A GPU diagnostics" \
  --body "OnePlus 6 port: UFS root/data boot support and hardware-verified Adreno 630 B9A depth-tested cube. Includes build/boot guide."
```

If `gh` already added a fork remote, use its existing remote or choose another name before `git remote add myfork`. Fork/Pull Request is the appropriate workflow when the upstream repository is not writable by your account. Do **not** force-push or rewrite upstream history.

## References

- [Main HakiOS build instructions](https://github.com/oosexgang/hakios-xnu-kernel/blob/main/docs/getting-started/building.md)
- [Phone boot instructions](https://github.com/oosexgang/hakios-xnu-kernel/blob/main/docs/getting-started/phone.md)
- [The `xl` USB loader](https://github.com/oosexgang/hakios-xnu-kernel/blob/main/xl)
- [U-Boot and flash-root notes](https://github.com/oosexgang/hakios-xnu-kernel/blob/main/docs/u-boot.md)
- [HakiOS configuration system](https://github.com/oosexgang/hakios-xnu-kernel/blob/main/docs/configs.md)
- [Userland/APFS image builder](https://github.com/oosexgang/hakios-xnu-kernel/blob/main/userland/build.sh)
- [Repository provenance and redistribution policy](https://github.com/oosexgang/hakios-xnu-kernel/blob/main/LEGAL.md)

*This records the observed OnePlus 6 development configuration, not a promise that a fresh upstream checkout boots unchanged. The last confirmed B9A GPU test passed on device, and a later build with `CONFIG_HAKIOS_UFS=y` reached iOS SpringBoard and Freeform.*
