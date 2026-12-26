# Enchilada microphone and Bluetooth work — 20 December 2026

## Status: partial implementation, no phone test

This does **not** implement a working internal microphone or prove full Bluetooth profile support. It fixes a concrete Bluetooth TX transport defect and adds an opt-in microphone SLIMbus service probe. No phone command, boot, flash, or recording was performed during this work. The separate Metal submission patch remains unchanged.

## Bluetooth change

Active migrated path: `enchilada_bt3990.c` starts `enchilada_bthci.c`, which uses `enchilada_btsk.c`. The newer generic `bt_host.c` is also present but is not the controller adapter this boot uses. The fix is applied to both the canonical driver sources and the active migrated files.

Previously `hakios_bthci_from_host()` returned void. When the 64 KiB bridge TX queue filled, it dropped the data; Skywalk still detached and freed the packet and advanced the slot. Losing HCI commands or ACL packets can leave the host waiting for a response or credit indefinitely.

The bridge now returns whether it accepted the complete buffer. On backpressure the Skywalk slot stays attached and unadvanced. Once the bridge drains space, it notifies the TX ring to retry. The copy still checks every buflet's address, offset, length and capacity. Oversized or invalid buflets follow the existing rejection path. No pairing, authentication or encryption checks were changed.

This is not evidence that the keyboard or speaker now works. Remaining investigations include RX queue saturation, UART send failures, profile-specific HCI/vendor-command behavior, native HID event delivery, A2DP audio routing and SCO/eSCO transport. No substitute HID parser or audio profile stack was added; those profiles should use iOS's existing stack when the transport works.

## Microphone finding and probe

The existing `hakios.mic.c` is for the POCO/redwood WCD938x/SoundWire hardware. It cannot be used for Enchilada by changing an AFE port number. Enchilada uses WCD9340 with SLIMbus; the migrated ADSP file explicitly omits microphone capture. No NGD/BAM message transport exists in this port.

New files `drivers/audio/mic845_qmi.h` and `drivers/audio/hakios.mic845.inc` implement the first DSP prerequisite, with counterparts beside `enchilada_adsp845.c` in the migrated tree. With `enchilada_mic=1`, after audio startup step 11, the probe:

1. Finds ADSP QRTR service 0x301, version 1.
2. Selects NGD 1's zero-based hardware instance 0, with ADSP as bus master.
3. Requests synchronous active power and then inactive power. It attempts release even after an active-request timeout, because a lost reply does not prove that no power vote was applied.
4. Logs request ID, send result, response validity, DSP result and error, and exposes `kern.hakios.mic845_probe_state`.

The QMI receive path matches source node/port, message ID, transaction ID and response type. Header and TLV lengths are checked, malformed or duplicate result TLVs are rejected, and QRTR service changes and the response mailbox share a lock. Existing speaker startup is unaffected when the argument is absent.

State 4 means **power probe completed and released**, not that a microphone is ready. This code never advertises a capture device, accesses codec MMIO or supplies fake microphone samples. Values other than 0 and 1 are rejected. Recording through `/dev/hakios-mic` remains unavailable on Enchilada.

A complete capture path still needs NGD message queues and BAM DMA (including stream 0x1806's IOMMU ownership), codec enumeration/reset/regulators/MCLK, WCD9340 microphone bias and ADC/decimator routing, SLIMbus channel allocation, AFE/ADM/ASM capture and correctly mapped PCM buffers. The existing iOS audio plug-in already reads mono 48 kHz S16 PCM from `/dev/hakios-mic`, but that node must only be supplied after those hardware dependencies work. A Bluetooth speaker test cannot substitute for proving this path.

## Files and validation

Canonical repository: `/media/filip/BuildDrive/hakios-xnu-kernel`.

Changed:

- `drivers/bluetooth/hakios.bthci.c`
- `drivers/bluetooth/hakios.btsk.c`
- `drivers/audio/hakios.adsp845.c`

Added:

- `drivers/bluetooth/tests/backpressure_test.py`
- `drivers/audio/hakios.mic845.inc`
- `drivers/audio/mic845_qmi.h`
- `drivers/audio/tests/mic845_qmi_test.c`

Migrated counterparts: `/media/filip/BuildDrive/hakios-migration-build/xnu-12377/bsd/dev/board/enchilada_bthci.c`, `enchilada_btsk.c`, `enchilada_adsp845.c`, `hakios.mic845.inc`, `mic845_qmi.h`.

Artifact directory: `/media/filip/BuildDrive/hakios-migration-build/mic-bt-20261220/`. All three migrated ARM64 kernel objects compile successfully, using their existing `.o.json` compiler templates; build logs are alongside the objects. No kernel was relinked: blindly relinking current sources is known to pull in unrelated post-slpi10 work that has caused EDL. These objects are not a bootable combined test image.

Desktop checks passed:

- Bluetooth test compiles the actual queue and Skywalk-slot functions with a fake ring. A full queue retains ownership, retry copies exactly once, and invalid buflet bounds are rejected. Passed against canonical and migrated sources with AddressSanitizer/UndefinedBehaviorSanitizer.
- Microphone QMI tests cover exact request bytes, success and remote errors, every response truncation, transaction/message mismatch, malformed TLV length, duplicate results and missing result. Passed with AddressSanitizer/UndefinedBehaviorSanitizer.
- Changed tracked source files pass `git diff --check`.

Run from the canonical repository:

```sh
python3 drivers/bluetooth/tests/backpressure_test.py
python3 drivers/bluetooth/tests/backpressure_test.py /media/filip/BuildDrive/hakios-migration-build/xnu-12377/bsd/dev/board
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined drivers/audio/tests/mic845_qmi_test.c -o /tmp/hakios-mic845-qmi-test
/tmp/hakios-mic845-qmi-test
```

Do not label these changes “full Bluetooth” or “microphone working.” Later testing requires a kernel linked from a verified slpi10 object set with only these changes, plus the separate GPU userspace image if desired. Neither a system APFS rebuild nor repartitioning is needed for these source changes. The hardware-facing pieces belong in the kernel; they cannot be installed by placing a userspace library in flashboot.apfs alone.

## Hardware and protocol references

Read for hardware facts and protocol definitions; Linux-specific implementation bodies were not copied into the HakiOS driver:

- [Linux v6.12 Enchilada device tree](https://github.com/torvalds/linux/blob/v6.12/arch/arm64/boot/dts/qcom/sdm845-oneplus-enchilada.dts): microphone bias supply routing.
- [OnePlus common audio links](https://github.com/torvalds/linux/blob/v6.12/arch/arm64/boot/dts/qcom/sdm845-oneplus-common.dtsi): SLIMBUS capture links to WCD9340.
- [SLIMbus NGD driver](https://github.com/torvalds/linux/blob/v6.12/drivers/slimbus/qcom-ngd-ctrl.c): QMI 0x301, select/power requests and enums, NGD message transport prerequisites.
- [WCD934x codec driver](https://github.com/torvalds/linux/blob/v6.12/sound/soc/codecs/wcd934x.c): codec routing and SLIMbus data channels.
- [Q6AFE driver](https://github.com/torvalds/linux/blob/v6.12/sound/soc/qcom/qdsp6/q6afe.c): DSP port configuration.

Downloaded reference files remain separately under `mic-bt-20261220/references/` with their original license headers. They are not compiled or linked into HakiOS.
