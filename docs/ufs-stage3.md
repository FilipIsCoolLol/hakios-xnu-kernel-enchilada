# OnePlus 6 UFS bring-up: Stage 3

Stage 3 is the first test that sends real storage commands through the kernel's own UFS host-controller path.
It uses the implementation already in `drivers/storage/hakios.ufs.c` and `drivers/storage/hakios.ufshc.c`.
It does not add a new controller implementation and does not enable writes.

The reference source for this stage is the `enchilada-bq27xxx` branch at commit
`c0c87502d3deb040d3f958cf6ea657e48abc6a48`.

## Safety boundary

- Every storage operation in this stage is a read or a status check.
- Do not pass `ufs_write=1`.
- Do not pass `ufs_native_leave=1` or `ufs_native_hang=`.
- Do not try WRITE, UNMAP, FORMAT UNIT, SECURITY PROTOCOL OUT, or other modifying commands.
- Do not flash a boot, GPT, userdata, or other partition as part of this test.
- Formatting Android `userdata` is not required. It does not make native UFS writes safer, and it destroys Android user data.

The kernel's native UFS command whitelist refuses host-to-device data transfers and commands outside its
explicit allowlist. The ordinary partition block devices remain read-only. The separate `ufs_write=1`
facility is not part of Stage 3 and must remain disabled.

## What this source actually sends

The distinction between a command accepted by the synthetic whitelist test and a command actually built
and sent to the controller matters:

| Operation | Stage 3 behaviour |
|---|---|
| TEST UNIT READY | Sent by the transfer-list proof after switching to the kernel's list |
| READ(10) | Sent for the native reads and byte-for-byte comparisons |
| READ(16) | Whitelist self-test only; no command builder in this revision |
| INQUIRY | Whitelist self-test only; no command builder in this revision |
| READ CAPACITY(10/16) | Whitelist self-test only; no command builder in this revision |
| REQUEST SENSE | Whitelist self-test only; no command builder in this revision |
| WRITE, UNMAP, and modifying commands | Refused; never sent |

Do not treat the synthetic whitelist checks as proof that the corresponding SCSI commands have reached the device.
Stage 3 deliberately starts with TEST UNIT READY and READ(10), the two operations the current code actually builds.

## Build configuration

From the repository root, with the Enchilada `.config` already created:

```sh
make ufs-stage3.config
make config
```

Confirm that the resulting configuration still enables `CONFIG_UFS=2` and that the generated boot arguments
contain `ufs=2`. This fragment only merges the UFS setting. It does not replace the rest of the phone's profile.

Build the kernel using the project's normal Enchilada build workflow. Do not flash it to a partition. Continue
using the established temporary boot path.

## Stage 3A: native reads and comparison

Keep the existing `ufs=2` argument and add these runtime arguments to the kernel command line:

```text
ufs_native=1 ufs_native_check=1
```

Do not use `ufs_native=3` for this test. Mode 3 only switches the transfer list in and out without sending a
storage command. Mode 1 enables the native path. `ufs_native_check=1` then performs the comparison test and
returns control to the loader when it finishes.

The test performs these checks, as available on the phone:

1. The controller and loader-provided DMA area pass the existing probe checks.
2. The kernel's TEST UNIT READY command completes in its own transfer list.
3. Each ordinary logical unit is identified by comparing its GPT header read through UEFI and through the
   native path. The current phone exposes six ordinary units.
4. Primary and backup GPT regions are compared between both read paths.
5. Known firmware partitions are compared where their corresponding partitions exist.
6. The first 8 MiB of `super` is compared when that partition exists.
7. Selected spread, scattered, and unaligned regions of `darwin` are compared when that partition exists.

The comparison uses READ(10) for native data transfers. It first obtains the reference bytes through the
UEFI-backed mailbox, then obtains the same ranges through the kernel's native controller path, and compares
the buffers byte-for-byte. A failed read or a mismatch stops the comparison.

The current phone's partition table does not yet contain a HakiOS `darwin` partition. Therefore the `darwin`
sample test will be skipped until that partition exists. The GPT, firmware-partition, and `super` checks can
still run. No userdata formatting is needed for them.

## Expected successful evidence

Look for all of the following, rather than relying on the fact that the kernel starts:

- `proof: TEST UNIT READY in this list's slot 0 came back here (OCS 0, ...)`
- `... GPT header read both ways is the same` for each mapped unit
