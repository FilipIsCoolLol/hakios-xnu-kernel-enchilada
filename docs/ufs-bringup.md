# OnePlus 6 UFS bring-up

This guide applies to the HakiOS Enchilada tree that already contains:

- `drivers/storage/hakios.ufs.c`
- `drivers/storage/hakios.ufshc.c`
- `drivers/storage/hakios.ufshc.h`
- the `UFS` driver entry in `drivers/storage/conf`
- the matching `storage` entries in `drivers/map`

The first milestone is not a new controller implementation. HakiOS already has
an XNU block-device frontend and an experimental native UFSHCI read path. The
first milestone is to enable the existing code conservatively, collect a clean
hardware report, and only then decide whether the native transport needs work.

## Hardware facts used by this port

The Linux SDM845 device tree describes the controller as
`qcom,sdm845-ufshc` at physical address `0x01d84000`. Its standard register
region is `0x2500` bytes; the separate inline-crypto region is at
`0x01d90000`. The controller uses the SDM845 QMP UFS PHY, two lanes per
direction, and an Apps SMMU stream entry of `0x100` with mask `0xf`.

The OnePlus common device tree enables the UFS controller and PHY, uses TLMM
GPIO 150 as the active-low UFS reset, supplies the controller from the 2.95 V
rail with a 600 mA maximum, and supplies the PHY from 0.88 V and 1.2 V rails.
These are reference values for later native initialization work. They are not
an instruction to reprogram regulators, clocks, reset, PHY or SMMU during the
initial probe.

Reference files (Linux source revision used for this bring-up research):

- [`sdm845.dtsi`](https://github.com/torvalds/linux/blob/d06ce6f1eb5eeffd4ebcfde345dc34a98131d106/arch/arm64/boot/dts/qcom/sdm845.dtsi)
- [`sdm845-oneplus-common.dtsi`](https://github.com/torvalds/linux/blob/d06ce6f1eb5eeffd4ebcfde345dc34a98131d106/arch/arm64/boot/dts/qcom/sdm845-oneplus-common.dtsi)
- [`ufs-qcom.c`](https://github.com/torvalds/linux/blob/d06ce6f1eb5eeffd4ebcfde345dc34a98131d106/drivers/ufs/host/ufs-qcom.c)
- [`ufshcd.c`](https://github.com/torvalds/linux/blob/d06ce6f1eb5eeffd4ebcfde345dc34a98131d106/drivers/ufs/core/ufshcd.c)
- [`phy-qcom-qmp-ufs.c`](https://github.com/torvalds/linux/blob/d06ce6f1eb5eeffd4ebcfde345dc34a98131d106/drivers/phy/qualcomm/phy-qcom-qmp-ufs.c)
- [Linux UFS driver documentation](https://www.kernel.org/doc/html/latest/scsi/ufs.html)

Linux's UFS host-controller layer forms UPIUs for SCSI commands, submits UTP
transfer requests, and decodes responses. Qualcomm's platform driver and the
QMP PHY driver supply the SoC-specific controller, clock, power and PHY
handling. Those Linux sources are hardware/protocol references, not source to
copy wholesale into XNU.

The UniXNU Enchilada research copy is useful for XNU-side UFS transport ideas,
but it contains SM8550/Sheng assumptions and explicitly lacks a OnePlus 6
hardware validation result. Do not copy its SM8550 clock, PHY or reset values
into this SDM845 port without independent evidence.

## Stage 1: loader-backed partition discovery and read-only probe

### Build configuration

Use the optional fragment added by this patch. It enables only the existing
`CONFIG_HAKIOS_UFS` driver symbol and does not edit the device's permanent
profile.

If the current `.config` already contains the working touchscreen, battery,
thermal and CPU settings, preserve those settings by merging only this
fragment:

```sh
make ufs-stage1.config
make config
make kernel
```

Alternatively, regenerate from the Enchilada profile and apply the fragment in
one step:

```sh
make DEVICE=enchilada enchilada_defconfig FRAGMENTS=ufs-stage1
make config
make kernel
```

Check the `make config` output and confirm that `ufs` is listed under drivers
built in. Keep the existing working kernel and loader available as a fallback.

### Boot arguments

Add these two arguments to the XNULOADER/kernel command line:

```text
ufs=2 ufs_native=2
```

The two arguments have separate roles:

- `ufs=2` asks XNULOADER to survey storage through the firmware's UEFI Block I/O
  protocol, build the shared block-I/O mailbox, and pass its physical address to
  the kernel as `ufs_shared_pa=`. The kernel frontend then creates `/dev/ufs_NAME`
  block devices and `/dev/rufs_NAME` character devices for the partitions
  reported by firmware.
- `ufs_native=2` asks for a native controller/firmware-handoff inspection only.
  The kernel's `ufshc_probe(..., only=true)` path reads the controller's
  registers and inspects the existing transfer-list state. It returns before
  allocating the native transfer slots, starting the native poller, switching
  the UTRL, ringing a doorbell, or sending a UFS/SCSI command.

If launching through the Makefile's `phone` target, the equivalent command is:

```sh
ARGS="$(tools/hakios-config.py args) ufs=2 ufs_native=2" make phone
```

If using another launcher, append the same two arguments to its kernel
command line instead.

### What this stage does and does not prove

A successful loader survey proves that firmware's existing UFS driver can
enumerate the storage and read the metadata needed to expose its partitions.
The kernel report checks whether the SDM845 UFSHCI controller still has the
expected firmware-initialized state and whether the native driver can safely
inspect it.

This stage does **not** prove that HakiOS can independently initialize the PHY,
clocks, regulators, reset or SMMU. It also does not prove native command
submission, arbitrary filesystem mounting, or persistent iOS boot.

The loader's `hc_init()` path normally records the firmware's transfer-list
address by reading controller registers. If it detects that a previous run
left the loader's own transfer list in the controller, its recovery path can
restore the saved UEFI list. The kernel's `ufs_native=2` inspection itself does
not take over the queue or submit commands.

### Write protection for Stage 1

Do not pass `ufs_write=1`, `ufs_native=1` or `ufs_native=3` during this first
test.

- `ufs_write=1` enables an existing, specially bounded Darwin-partition write
  path. It is not needed for discovery and must remain off.
- `ufs_native=1` activates native queue use and read-command submission. That is
  a later stage.
- `ufs_native=3` performs a queue handoff dry run. It sends no storage command,
  but it does write UFSHCI transfer-list control registers, so it is not a
  read-only register probe.

### Expected evidence in the log

Look for messages equivalent to:

- the loader's UFS survey reporting raw units and GPT partitions;
- `ufs: block service:` from XNULOADER;
- `ufs: <N> partitions ... /dev/ufs_NAME ...` from the kernel;
- `ufs: native: controller at ...` with CAP, VER, HCE and HCS values;
- the native probe stating that `ufs_native=2` requested inspection only.

The exact number and names of partitions must come from the phone's live GPT;
do not assume a fixed list. If the loader does not pass `ufs_shared_pa=`, the
kernel frontend cannot create the partition devices. If the native controller
inspection refuses the handoff, keep using the loader-backed block devices and
send the full log for review.

## Later stages

Do not advance automatically. Each stage needs the preceding stage's log and
an explicit review of the observed controller state.

### Stage 2: dry transfer-list handoff

After Stage 1 passes, review the offered transfer-list memory, UEFI's original
UTRL address, doorbell/completion state, reserved-memory boundaries and loader
recovery path. Only then consider `ufs_native=3`. It switches the controller's
transfer-list registers to the loader-provided test area and back without
sending a storage command. Confirm that the loader restores its own list on
normal return and after an interrupted run before proceeding.

### Stage 3: native read-only command path

After the dry handoff passes, review DMA addressability, cache maintenance,
PRDT bounds, slot ownership, timeout handling, completion status and SCSI
response parsing. The current native whitelist is intended to allow read-only
commands (including READ(10)/READ(16), TEST UNIT READY and capacity/inquiry
commands) and reject data-out/write commands. Verify that property in the exact
source being built before enabling `ufs_native=1`.

Use the existing native-versus-loader comparison facility only after the
native read path has been reviewed. The comparison should read the same ranges
through both paths and require byte-for-byte agreement. A successful build is
not a substitute for this hardware test.

### Stage 4: block-device and partition validation

Validate capacity, logical block size, partition offsets and bounds against the
loader's UEFI Block I/O view. Validate GPT signatures, header CRC, partition
array CRC, backup GPT and all partition ranges before exposing any new raw
partition mapping. Continue to reject out-of-range I/O.

### Stage 5: filesystem access

Only after block reads and partition boundaries are reliable should filesystem
mounting be added. Begin read-only. APFS support, volume/container discovery,
snapshots and the exact root-volume arrangement are separate requirements
from UFS command transport.

### Stage 6: persistent iOS boot

Booting iOS from internal UFS requires more than a working block device. The
boot chain must load the required boot artifacts, XNU must locate and mount the
correct APFS system/root volume, and the init/userland startup assumptions must
work with persistent storage instead of the current RAM-backed layout.

### Stage 7: controlled writes and updates

Write support is a separate review. Start only with a dedicated HakiOS-owned
scratch/data area, verified partition bounds, read-back verification and a
recovery plan. The existing `ufs_write=1` path is restricted to a particular
Darwin partition layout and reserved range; it is not a general-purpose raw
UFS writer. Do not enable it as part of Stage 1.

## Test report to collect

For each stage, keep the exact kernel and loader revisions and capture:

- complete boot arguments;
- loader UFS survey and controller handoff messages;
- kernel UFS messages and panic/exception details, if any;
- the built-in driver list from `make config`;
- whether the device returned to Android/loader normally.

Do not report a stage as passed based on compilation alone. A stage passes only
when its stated hardware behavior is observed and the loader's storage service
remains recoverable.
