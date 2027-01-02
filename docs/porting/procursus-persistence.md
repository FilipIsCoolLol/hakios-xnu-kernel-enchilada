# Procursus persistence for flash-root boots

Implemented 6 December 2026. Host tests and cross-compilation are recorded below;
phone save/restore across two boots still requires hardware validation.

## Filesystems and boot ordering

The existing journaled HFS+ data slice (`var_hfs=ufs_darwin_data`) remains mounted
on `/private/var`. Nothing is repartitioned or formatted. `/var/jb` remains a
symlink to `/private/preboot/jb-rw/procursus`; `jb-rw` is a fresh ramfs mount, so
LaunchServices sees the same preboot namespace used by the working installation.

Before launchd or package services start, init asks the native
`/redwood/bin/procursus_store` helper to restore a verified snapshot. The helper
uses the stock iOS libarchive library and CommonCrypto from the mounted stock
shared cache, with no executable or library dependency on the prefix being restored.

The restore command accepts only an absent live prefix, no ready marker, and a
caller whose parent is PID 1. It checks SHA-256 and length before extracting into
an unpublished sibling directory. Archive traversal and hard links outside the
tree are rejected. Only a complete tree containing the package database, account
file, dpkg executable and preparation script is renamed to `procursus`.
A failed extraction halts startup; userspace never sees a partial restore.
If neither committed snapshot passes validation, init populates the original
bootstrap. A failure to mount a requested HFS+ data volume also halts this flash
boot, rather than silently presenting a new empty RAM installation.

Init retains mobile ownership initialization and runs `pwd_mkdb -p` against the
restored account file. Only then does `prepare` install package transaction hooks
and mark the prefix ready. The bootstrap launch job runs the restored `prep.sh`
and marks initialization complete after it succeeds. Its existing bounded app
registration retries remain active, and the wrapper prints the application
registry after startup so restored preboot paths can be inspected.

## Stored state and atomic replacement

Under the existing HFS+ directory `/private/var/hakios/`:

- `procursus.current`: current verified archive, root-owned mode 0600.
- `procursus.previous`: the last valid archive preceding it.
- `procursus.lock`: serialization lock for snapshot saves.

Each archive has a versioned 64-byte header containing its payload length and
SHA-256, followed by an uncompressed restricted-PAX stream. Permissions, numeric
UID/GID, symbolic links, hard links, timestamps, ACLs, flags and filesystem-provided
extended attributes are carried by libarchive. A transient socket cannot be
restored meaningfully and is omitted with a diagnostic. Original graft links into
the immutable bootstrap are kept as links; the matching bootstrap remains in
`flashboot.apfs`. Newly installed or replaced files are archived in full.

A save writes a new temporary file, finishes the archive, writes its digest,
fsyncs the file and verifies it by reading it back. If the current snapshot is
valid, a hard link preserves it as the previous snapshot before atomic rename of
the completed new file over `current`. Directory metadata is flushed; filesystems
without directory fsync use a logged filesystem sync fallback. A failed save keeps
the previous valid state. Temporary writes never replace a committed file before
verification. Interrupted staging files are removed under the snapshot lock at
restore, preventing abandoned writes from accumulating on HFS+. Saving needs enough free HFS+ space for a new snapshot while the two
committed generations remain present; a space failure preserves those generations.

The snapshot is a copy of the complete writable prefix, including the package
manager's databases, sources, packages, applications, libraries and configuration.
It is not a filesystem-native point-in-time snapshot: package changes are excluded
using package locks, while ordinary applications can still update their own files.

## Save triggers and package safety

`com.hakios.procursus` runs a root watcher. Successful bootstrap preparation queues
the first snapshot. APT and dpkg post-invoke hooks enqueue later saves; they do not
perform a synchronous copy while their parent holds dpkg locks. The watcher also
checks the package database fingerprint, covering direct dpkg transactions.

Every 90 seconds the same watcher flushes the HFS+ data volume and checks the
writable prefix for edits outside package transactions. It rotates the archives
only when the tree changed, so an idle phone does not keep rewriting the prefix.

Before copying, the saver takes its serialization lock and fcntl write locks on
`Library/dpkg/lock-frontend`, `Library/dpkg/lock`, APT's lists lock and archives lock.
It defers while another package transaction owns any of these. Pending numbered
dpkg journal updates, missing package status records, half-installed/configured
packages, pending triggers or reinstreq states defer a save. Failed transactions
therefore cannot replace a known-good snapshot with an incomplete package state.

The watcher uses the existing `kern.hakios.var_save` return handshake. A controlled
kernel return asks it to save while userspace and HFS+ remain usable; it flushes
HFS+ before acknowledging the attempt. Save failures are logged and retain the
previous snapshot. `xl run` supplies `var_save_ms=120000` for flash-root HFS boots
unless explicitly overridden, allowing up to two minutes for slow storage. Other
launch methods must pass this timeout themselves; the older kernel default is 20
seconds. After a sudden loss of power, the last committed snapshot is the
recovery point for the RAM-backed prefix. The settings and app data under
`/private/var` live directly on HFS+ and use that filesystem's recovery.

**Do not enable `var_store=1`.** The old raw-slot archive overlaps the existing HFS+
region. Init skips it after a persistent mount, and the old var_store executable
now refuses all raw-store operations whenever `var_hfs` is specified or the new
persistence ready marker is present. The new helper only writes ordinary HFS+
files and never opens a raw UFS device.

Diagnostics are written to the console and appended to the root-owned
`/private/var/hakios/procursus.log`, so SSH can inspect earlier boots even when
the USB log stream was disconnected. Request-file creation itself does not run
a snapshot while package locks are held.

## Build and verification

Use the existing image parameters, with `REBUILD_BOOTSTRAP=1` to compile the new
init and raw-store guard. The native snapshot helper is built from source even
with `PREBUILT=1`; existing graphics and driver-support libraries are reused.

```sh
DEVICE=enchilada THEOS=/media/filip/BuildDrive/theos-hakios \
PREBUILT=1 REBUILD_BOOTSTRAP=1 REST=1 GL=1 BT=1 MODEM=1 \
SSH=1 SSH_PASSWORD=alpine FLASHBOOT=1 CRYPTEXES=flash CHECK=1 \
userland/build.sh
```

Host verification compiles the production implementation against host libarchive
in an explicitly enabled test mode. Its paths are redirected to a disposable
temporary tree. Production iOS builds contain no path override.

```sh
cc -DPROC_STORE_TEST -Wno-deprecated-declarations -Wall -Wextra \
 userland/src/procursus_store.c -Wl,-l:libarchive.so.13 -lcrypto \
 -o /tmp/hakios-procursus-store-test
python3 tools/test-procursus-store.py
```

Thirteen tests cover a complete round trip, application files, modes/ownership,
symlinks, hard links, named pipes, supported xattrs, interrupted atomic replacement,
corrupt-current fallback, no valid snapshots, refusal to restore into a live tree,
package locks, incomplete/empty package databases and initialization gating. Archive traversal and external-symlink attacks are also tested.
Native iOS helper, init and var_store binaries have also been cross-compiled.
These checks do not prove this phone's libarchive/HFS+/ramfs metadata behavior;
the following hardware test is required before calling persistence device-verified.

1. Upload the updated startup images in a fresh loader session and boot the usual
   flash-root command with `var_hfs=ufs_darwin_data ufs_write=1`. Keep the existing
   driver arguments. Do not add `var_store=1`.
2. Look for `no valid snapshot`, `populated original`, `prefix ready` and bootstrap
   registration, followed by `save COMMITTED` in the console.
3. Install a small package, add a source or configuration change, and wait for its
   completed package save. A manual `procursus_store save` over SSH can capture
   additional prefix changes once initialization has completed.
4. Return through the controlled loader path; inspect the save trigger and commit
   lines. Upload the same images and boot again.
5. Confirm `restoring verified .../procursus.current`, `restore committed`,
   `users resolvable`, and the restored applications in both uicache's registry and
   SpringBoard. Confirm package versions, repositories, account settings and theme
   selection remain. Test failed package transactions without erasing any snapshots.

## Direct persistent backing at the preboot path

The current drivers cannot safely provide this yet:

- `bsd/miscfs/bindfs/bind_vfsops.c` forces both `MNT_RDONLY` and `MNT_NOSUID`.
  `bind_vnops.c` rejects directory mutations and does not provide a complete
  writable alias. Removing the read-only mount flag alone is insufficient and
  would also leave login's setuid requirements broken.
- `bsd/vfs/vfs_syscalls.c` explicitly rejects mounting a block device already
  mounted elsewhere (`vfs_mountedon`, `EBUSY`). Mounting the same HFS+ slice a
  second time on `/private/preboot/jb-rw` is therefore not supported.
- The current mount interface requires a block device; an arbitrary file stored
  on HFS+ is not directly mountable as an APFS/HFS volume through this path.

A future writable alias filesystem with full vnode write/rename/link/xattr,
permission and setuid behavior could expose a directory of the existing HFS+
volume under preboot without a second disk mount. It would also need explicit
LaunchServices testing. Until that is implemented and tested, the verified
snapshot approach preserves the established working application path.

No UFS layout, HFS+ formatting, Android partition, or boot slot change is part of
this implementation. The requested boot_b work was subsequently cancelled.

## First phone runtime results, 6 December

On the phone at `192.168.246.142`, the new watcher registered and committed its
initial snapshot. The existing Procursus source plus Havoc, Chariz, SparkDev,
iVintageRepo, PoomSmart and opa334 were restored to Sileo. NewTerm 3 Beta,
SnowBoard, its standalone settings application and icon-mask extension, and Solid
Glass 26 Rootless were installed. The user installed TrollHelper/TrollStore and
neofetch separately; no TrollStore bundle copy was performed in this session.

NewTerm was observed with its real UID-501 zsh child on a PTY, and the user confirmed
it worked. The new preboot volume was 0755 and PAM's module-path security check
passed, so the prior PAM module relocation workaround was unnecessary in this boot.
The SnowBoard helper entry was already present in kern.exec_inject. Its preferences
contained radius/size/label settings and no enabled theme selection; Solid Glass
was installed without applying it.

The watcher deferred while dpkg locks/journal updates were active, then committed
successful saves. The final current/previous snapshots were each about 87 MiB,
with payload length 90,860,544 bytes, and native SHA-256 verification reported
success. A read-only archive listing confirmed NewTerm, SnowBoard, TrollHelper,
Sileo's source file, SnowBoard preferences and neofetch were present in the saved
snapshot. Temporary native diagnostic probes were removed from the phone.
A complete phone reboot/restore and subsequent app registration remain unverified.
