# OnePlus 6 HakiOS Port Notes

**Device:** OnePlus 6 (`enchilada`)
**SoC:** Qualcomm Snapdragon 845 (`SDM845`)
**Kernel:** Apple XNU `xnu-8796.121.2`
**Kernel version reported at boot:** Darwin Kernel Version `22.5.0`
**iOS userspace used for testing:** iOS 16.5
**Project:** HakiOS, adapted for the OnePlus 6
**Maintainer:** Filip

This document records the bring-up work, the decisions made, the tests that passed, and the work that remains. It describes the local OnePlus 6 port based on the HakiOS/XNU 8796.121.2 code line. It should not be confused with the newer, separately developed `common` branch of the upstream repository.

---

## 1. Project goal

The goal is to boot an iOS userspace on the OnePlus 6 using HakiOS and a device-specific port for `enchilada`.

The work is split into several layers:

1. **Boot firmware and loader:** get the phone into the HakiOS loader and preserve a working USB connection to the host computer.
2. **XNU kernel:** boot the Darwin kernel on the Snapdragon 845.
3. **Board support:** describe the OnePlus 6 hardware and enable only the device drivers that have been adapted for it.
4. **Touchscreen:** power and initialise the Synaptics controller, read contacts, and publish input events.
5. **iOS input bridge:** pass the kernel's touch samples to the iOS window server through HakiOS's existing virtual HID input path.
6. **Other hardware:** continue with display brightness, GPU acceleration, buttons, audio, Wi-Fi and other subsystems as separate tasks.

The current major achievement is that the phone boots iOS and the physical touchscreen can navigate the iOS interface.

## 2. Device preparation and project setup

The target is the OnePlus 6, codename `enchilada`, with the Qualcomm Snapdragon 845 / SDM845 platform.

The phone was restored to OxygenOS 11 using the OnePlus MSM restoration tool, then prepared for bootloader-unlocked development. The bootloader was unlocked and the boot image / verified-boot setup was adapted for development. Device partitions and important firmware areas were backed up for recovery purposes.

The Android device tree was obtained from the phone's own firmware environment. The live flattened device tree is useful because it contains the hardware description actually provided by the phone, including enabled nodes and applied overlays. The HakiOS device-generation workflow was used to create an initial `enchilada` package from this information.

The device package contains, among other things:

- `devices/enchilada/device.conf`
- `devices/enchilada/soc.args`
- `devices/enchilada/soc/`
- `devices/enchilada/configs/`
- `devices/enchilada/drivers/input/`
- `devices/enchilada/u-boot/`
- `devices/enchilada/metal.args`

The device configuration identifies the board as a OnePlus 6, vendor OnePlus, SoC SDM845, and uses `enchilada_defconfig`.

An earlier device-generation command used this general form:

```bash
tools/hakios-device.py new enchilada \
  --soc sdm845 \
  --soc-title "Snapdragon 845" \
  --title "OnePlus 6" \
  --vendor OnePlus \
  --maintainer Filip \
  --fdt enchilada-oos11.fdt
```

The exact FDT filename depends on where the extracted device tree is stored.

## 3. Why U-Boot is used

The current reliable entry path uses the U-Boot firmware profile:

```bash
DEVICE=enchilada XL_FIRMWARE=u-boot ./xl enter
```

The practical reason for choosing U-Boot is USB connectivity. **USB works reliably through this U-Boot path**, allowing the host-side `xl` tooling to find and communicate with the loader. That is essential for entering the loader, issuing commands and retrieving diagnostic output.

Earlier loader experiments had unreliable USB behaviour. The phone could appear as a fastboot-like USB device, but commands such as `fastboot getvar` could stall. USB enumeration alone did not prove that the loader's command endpoint was ready to receive data. The U-Boot route provided a working way around that problem for the current development workflow.

A successful entry reports:

```text
xl: loader is up
```

Sometimes the first attempt reports that it is waiting for the phone before the loader comes up. Re-running the same command has also resulted in `xl: loader is up`.

The U-Boot device-specific files are kept under:

```text
devices/enchilada/u-boot/files/
```

They include the OnePlus 6 device tree, U-Boot environment, board configuration and U-Boot device-tree integration.

**Development rule:** keep using the known-working U-Boot/USB route while debugging the kernel and drivers. Do not change the boot firmware and the touchscreen driver at the same time. Keeping one known-good boot path makes failures easier to isolate.

## 4. Kernel and build context

The kernel source used for this port is Apple's XNU `xnu-8796.121.2`, corresponding to Darwin 22.5.0. The iOS userspace being tested is iOS 16.5. These version numbers refer to different things:

- **iOS 16.5:** iOS userspace release.
- **Darwin 22.5.0:** kernel / operating-system version reported by XNU.
- **XNU 8796.121.2:** source version used for the kernel.

The kernel was built through the HakiOS build flow, using `make kernel` in the project checkout. This is the HakiOS build, not a UniXNU build.

The local XNU source tree is laid out at:

```text
xnu-src/xnu-8796.121.2/
```

The compiled kernel output observed during the work was:

```text
xnu-src/xnu-8796.121.2/BUILD/obj/DEVELOPMENT_ARM64_BCM2837/mach.development.bcm2837
```

The generated XNU tree is a build area. The maintained Enchilada driver source belongs in the device package, not in a generated copy under `xnu-src/`.

## 5. Earlier USB / loader debugging

Before using the working U-Boot entry path, the loader's USB behaviour was a major obstacle.

The earlier USB path could expose a device that looked like a fastboot interface. Host tools sometimes detected it, but requests such as `getvar` could wait indefinitely. USB enumeration was therefore not enough to prove the loader's USB command loop was functional.

The investigation included checking USB traffic and the loader's event handling. One suspected problem was that the USB-connected state was not being set correctly when the device-state-change event arrived, leaving the command endpoint unavailable to the host. The observed USB traffic included cancelled transfers while waiting for a response.

The important lesson was to distinguish these states:

1. The phone enumerates on USB.
2. The host can open the USB interface.
3. The device has armed the relevant endpoint and accepts an OUT command.
4. The loader processes the command and returns a response.

Only the final steps prove that the loader transport works. The U-Boot path became the practical route because the USB connection works there.

## 6. OnePlus 6 touchscreen hardware

The OnePlus 6 touchscreen controller is a **Synaptics S3706B using the RMI4 protocol over I²C**.

The relevant hardware details established during bring-up are:

| Item | Value |
|---|---|
| Touch controller | Synaptics S3706B / RMI4 |
| I²C address | `0x20` |
| Qualcomm controller | QUPv3 GENI I²C |
| GENI SE base | `0x00a90000` |
| GENI wrapper base | `0x00ac0000` |
| I²C rate | 400 kHz |
| SDA GPIO | 49 |
| SCL GPIO | 50 |
| Touch VIO level-shifter enable | GPIO 88 |
| Touch reset | GPIO 99, active low |
| Touch interrupt | GPIO 125, falling edge |
| TLMM base | `0x03400000` |
| Controller VDD | PM8998 LDO28, `vreg_l28a_3p0` |
| VIO | Separate from controller VDD; GPIO 88 controls the VIO level-shifter supply path |

Reset timing used by the driver:

1. Hold reset high for approximately 10 ms.
2. Drive reset low for approximately 10 ms.
3. Drive reset high again.
4. Allow approximately 200 ms for controller startup.

The controller VDD and VIO are separate power requirements. Powering only one rail is not sufficient. The existing stage-two GPIO 88 path handles the VIO level-shifter supply; PM8998 LDO28 supplies the controller VDD.

## 7. PM8998 LDO28 and RPMh bring-up

A significant part of the touchscreen work was getting the controller's 3.0 V supply enabled correctly through Qualcomm RPMh.

### 7.1 CMD_DB address correction

An early assumption treated `0x861e0000` as the actual command database address. That was incorrect for this device.

The OnePlus device tree contains a CMD_DB locator property at:

```text
0x0c3f000c
```

That address is the locator property, not the physical base of the shared CMD_DB table.

The reserved CMD_DB shared RAM used by the SDM845 is at:

```text
0x85fe0000
```

Because this is shared RAM, it must be mapped with `ml_io_map_wcomb()`, not `ml_io_map()`.

### 7.2 RPMh RSC details

The Apps RSC driver windows identified on the platform are:

```text
DRV0  0x179c0000
DRV1  0x179d0000
DRV2  0x179e0000
```

The relevant device-tree properties include:

```text
qcom,tcs-offset = 0xd00
qcom,drv-id = 2
```

The Apps RSC has Active TCS IDs 0 and 1. The driver uses TCS0 for the LDO28 requests. The RSC is version 1.1, so the legacy / pre-v3 register layout applies. The legacy TCS stride is 672 bytes (`0x2a0`) and the command stride is 20 bytes.

The CMD_DB parser finds the `ldoa28` resource at:

```text
0x42100
```

### 7.3 Polled completion handling

Linux normally enables the Active TCS completion interrupts because it has an interrupt handler to complete the RPMh transactions. The HakiOS driver uses polling and does not have that Linux interrupt handler.

The first implementation incorrectly refused to proceed when Active TCS IRQs were already enabled. The follow-up implementation masks the selected TCS completion IRQ while the polling transaction is in progress, then restores the previous IRQ-enable state. This allowed the polled request to complete without introducing an unhandled interrupt path.

### 7.4 Successful LDO28 sequence

The working sequence sends the following requests to the `ldoa28` resource:

| Resource offset | Value | Meaning |
|---|---:|---|
| `0x42100` | `3000` (`0xbb8`) | Set voltage to 3000 mV |
| `0x42108` | `7` | Set HPM mode |
| `0x42104` | `1` | Enable the regulator |

The boot log showed successful completion for all three requests on TCS0, with the command status reporting completion. The driver then reported LDO28 enabled at 3000 mV in HPM mode.

This was the first major touchscreen hardware milestone: the driver could power the controller using the correct Qualcomm power-management path.

## 8. GENI I²C and RMI4 discovery

After the power sequence and reset, the driver initialises the GENI I²C controller at 400 kHz and probes the touchscreen at I²C address `0x20`.

The first successful probe reported:

```text
RMI4 address 0x20 ACK probe rc=0 tries=1 IOS=00000003
```

The GENI diagnostics were clean, with no NACKs, timeouts, errors or recovery attempts in that probe.

The driver was then advanced to stage three using:

```text
enchilada_touch_steps=3
```

The RMI4 Page Description Table scan found three functions and three interrupt sources:

```text
PDT scanned functions=3 IRQs=3 IRQ registers=1 F01=1 F12=2
F34 query=0023 control=000c data=0000 irq=0/1
F01 query=002b control=000d data=0006 irq=1/1
F12 query=004a control=0013 data=0008 irq=2/1
F01 manufacturer=01 query1=e0 product='S3706B' status=81
F12 descriptor objects=10 data1=80@0 read=80 max=1079x2279 orient=0
```

This established that:

- F34 was found.
- F01 was found and identified the device as `S3706B`.
- F12 was found and exposed the absolute touch data.
- The controller reports up to 10 touch objects.
- The F12 data packet is 80 bytes, with Data1 starting at offset 0.
- The reported coordinate range is 1079 by 2279.

F01 initially reported the unconfigured status bit. The driver successfully ran the F01 configure operation; the stage-three test stopped cleanly after the requested stage.

## 9. Live touch polling and event generation

The next test used:

```text
enchilada_touch_steps=4
```

Stage four runs live touch polling. The tested configuration used a 100 Hz polling rate, which corresponds to a 10 ms polling interval. The test read F12 data on every polling cycle rather than waiting for an interrupt gate.

The driver reads each eight-byte contact record and recognises the supported object types, including finger, stylus, unclassified and gloved. For each valid contact it extracts:

- Contact identifier
- X coordinate
- Y coordinate
- Pressure / Z value
- Width and height values

The controller's coordinate range is mapped to the input API's normalised 0–65535 coordinate range. The driver tracks active contact IDs and publishes:

- `HAKIOS_TOUCH_DOWN` when a new contact appears.
- `HAKIOS_TOUCH_MOVE` while an existing contact moves.
- `HAKIOS_TOUCH_UP` when the contact disappears.

It publishes those events through:

```c
hakios_touch_post(type, finger, x, y);
```

### 9.1 What the polling counters mean

The stage-four summary prints fields similar to:

```text
polls=300 frames=300 contacts=1 bus_errors=0 backoffs=0 status=00 last_rc=0
```

- `polls`: number of polling iterations.
- `frames`: successful F12 contact-frame reads.
- `contacts`: number of contact IDs currently marked active at the instant of the summary.
- `bus_errors`: I²C / RMI read failures.
- `backoffs`: recovery pauses after repeated errors.
- `status`: last F01 status value.
- `last_rc`: last return code.

A short tap can happen entirely between one-second summaries and therefore may not appear as `contacts=1` in the summary. A held finger should appear as one active contact. A transition back to zero indicates release.

### 9.2 Physical touchscreen test result

During the longer physical test, the log showed both zero-contact and one-contact states. For example:

```text
polls=100 frames=100 contacts=0 bus_errors=0 backoffs=0 status=00 last_rc=0
polls=300 frames=300 contacts=1 bus_errors=0 backoffs=0 status=00 last_rc=0
polls=400 frames=400 contacts=1 bus_errors=0 backoffs=0 status=00 last_rc=0
polls=1100 frames=1100 contacts=0 bus_errors=0 backoffs=0 status=00 last_rc=0
polls=1300 frames=1300 contacts=1 bus_errors=0 backoffs=0 status=00 last_rc=0
```

The user was physically touching the display during this test. The changes from zero to one and back to zero confirmed that the controller was reporting real contact and release states. `frames` kept pace with `polls`, while `bus_errors` and `backoffs` stayed at zero.

This verified the physical sensor, power sequence, reset, I²C communication, RMI4 discovery, F12 contact reads and basic one-finger event generation.

It did not, by itself, prove that iOS was receiving the events. That required a normal iOS boot test.

## 10. How the iOS input bridge works

The existing HakiOS input pipeline is designed to separate hardware-specific touch drivers from iOS event delivery.

The intended path is:

```text
Synaptics S3706B
      |
      v
Enchilada RMI4 touchscreen driver
      |
      |  hakios_touch_post(DOWN / MOVE / UP, ...)
      v
HakiOS kernel touch queue
      |
      |  /dev/hakios-touch
      v
Existing userland injector in backboardd
      |
      |  virtual HID digitizer events
      v
IOHID event system / iOS window server
      |
      v
SpringBoard and iOS applications
```

The kernel side provides the shared input queue through `/dev/hakios-touch`. The hardware driver does not need to know about the iOS interface or the identity of another phone's touchscreen controller. It only needs to post correctly formatted HakiOS input samples.

The userland injector reads the same queue and synthesises virtual HID digitizer events for the window server. This design allows different hardware drivers to feed the same iOS input path.

### Important decision: do not duplicate or rename the driver

There was an idea to copy the OnePlus 6 driver and rename it as the POCO X5 Pro touchscreen driver so that an existing injector path might recognise it. That is unnecessary and incorrect for this design.

The Enchilada driver already calls `hakios_touch_post()`. The generic queue is the interface between hardware and userland. A second driver, a fake POCO driver name, or a duplicate injector implementation should not be needed when the existing queue and injector are working.

## 11. First successful iOS touch interaction

After the stage-four hardware test, the phone was booted normally into iOS with the Enchilada touchscreen driver enabled.

The surprising result was that touch worked without a separate injector modification.

The user confirmed that they could:

- Open Settings.
- Navigate between Settings pages.
- Open General and About.
- Use Control Center.
- Navigate around the iOS interface with physical touchscreen input.
- See the wallpaper appear while using the interface.

This is strong end-to-end confirmation that the physical touch controller, Enchilada driver, HakiOS queue, existing userland injector and iOS event handling are connected correctly.

The brightness slider did not change display brightness. That is a separate display / backlight integration issue and does not indicate a touchscreen failure.

The interface was also very slow during this test. The touchscreen events were working, but overall UI performance and graphics acceleration remain separate areas to investigate. Do not treat successful touch input as proof that the GPU / Metal path is complete.

### Confirmed versus not yet confirmed

| Feature | State | Evidence / notes |
|---|---|---|
| U-Boot entry and USB transport | Working | `xl: loader is up` through `XL_FIRMWARE=u-boot` |
| XNU / iOS boot | Working | iOS interface reached on the OnePlus 6 |
| LDO28 controller power | Working | RPMh voltage, mode and enable requests completed |
| GENI I²C communication | Working | Address `0x20` ACK; clean probe diagnostics |
| RMI4 function discovery | Working | F01, F12 and F34 found; S3706B identified |
| F12 contact polling | Working | Successful frames at 100 Hz; no bus errors in the test |
| Physical one-finger contact and release | Working | Contact count changed from 0 to 1 and back to 0 |
| iOS touch input | Working | Settings, General, About and Control Center navigated by touch |
| Multitouch | Not fully verified | The controller reports up to 10 objects, but a deliberate multi-finger iOS test is still needed |
| Display brightness control | Not working yet | Slider did not change brightness; investigate backlight separately |
| GPU / Metal acceleration | Not established by this test | UI was slow; touch success does not prove graphics acceleration |
| Enchilada buttons driver | Not confirmed here | Driver source exists, but this document records no complete validation |
| Wi-Fi, audio, camera and other peripherals | Not validated here | Separate bring-up tasks |

## 12. Source files and what belongs in Git

The maintained Enchilada touchscreen source is:

```text
devices/enchilada/drivers/input/hakios.enchilada_touch.c
```

The associated input driver configuration is:

```text
devices/enchilada/drivers/input/conf
```

The buttons driver source is:

```text
devices/enchilada/drivers/input/hakios.enchilada_buttons.c
```

The generated / mirrored XNU source copy observed during development is:

```text
xnu-src/xnu-8796.121.2/bsd/dev/hakios.enchilada_touch.c
```

That generated copy is not the canonical source to maintain or commit. Keep the actual maintained driver in `devices/enchilada/` and use the project's build / sync process to populate the XNU tree.

The `devices/` path is ignored by the repository's `.gitignore` in the common checkout, so adding device files to a fork may require explicit `git add -f` commands. Do not force-add the entire directory blindly.

The device directory contains numerous development backups, including `.bak`, `.orig` and crash-dump copies. These are for local recovery and debugging only. Do not publish them.

### Files that should not be committed

Do not commit:

- Backup copies of the touchscreen source or configuration.
- Crash dumps and diagnostic scratch files.
- Generated XNU build output or temporary object files.
- Extracted vendor firmware or proprietary UEFI binaries.
- Apple's IPSW contents, iOS system images, personal device images or keys.
- Local logs unless a specific, sanitised excerpt is intentionally added as documentation.

Commit source code, device configuration, build configuration, scripts and documentation that are required to reproduce the port.

## 13. GitHub fork and branch setup

The intended fork is:

```text
https://github.com/FilipIsCoolLol/hakios-xnu-kernel-enchilada
```

The original upstream repository is:

```text
https://github.com/oosexgang/hakios-xnu-kernel
```

Local remotes:

```text
origin    https://github.com/FilipIsCoolLol/hakios-xnu-kernel-enchilada.git
upstream  https://github.com/oosexgang/hakios-xnu-kernel.git
```

The local development branch is:

```text
enchilada-touchscreen
```

The local `main` branch and `upstream/main` were both verified at:

```text
63fc2b4633bac3af8e57dadab9f5a8d4cb940438
```

The fork's default branch was `common`, but this is a different history from the local legacy HakiOS/XNU 8796.121.2 `main` branch. The development branch was created from local `main`, which matched `upstream/main`. Do not rebase this work onto the unrelated `common` history without a deliberate migration plan.

The general publishing workflow is:

```bash
git status --short
git add <modified-tracked-files>
git add -f <specific-new-device-files>
git diff --cached --stat
git diff --cached --check
git diff --cached
git commit -m "Add OnePlus 6 Enchilada device support"
git push -u origin enchilada-touchscreen
```

Only modified tracked files and new required source/configuration files need to be included. The unchanged HakiOS base is already present in the fork's history; do not upload the entire repository as a new copy.

Before publishing, check the device manifest / device-discovery mechanism for this version of HakiOS and ensure the Enchilada package is registered in the correct way. The exact manifest format differs between HakiOS project generations, so do not copy instructions from the newer `common` branch into the older XNU 8796.121.2 checkout without checking its local tools.

## 14. General development practices

### Change one layer at a time

When debugging hardware, keep the known-good boot firmware and loader unchanged while working on a driver. When changing the loader, use a known-good kernel. This makes regressions much easier to isolate.

### Keep a known-good build

The first kernel that successfully reads real touch data and the first kernel that successfully navigates iOS should be preserved separately. Verify that backups exist before making further changes. Record the source revision and build configuration associated with each known-good kernel.

### Use staged bring-up

The touchscreen was brought up in small, testable stages:

1. Confirm required rails and GPIO sequencing.
2. Confirm GENI I²C controller initialisation.
3. Confirm the controller ACKs at its I²C address.
4. Scan the RMI4 PDT and identify F01/F12.
5. Configure F01 and discover the F12 report format.
6. Poll live contact data and validate contact-down / contact-up transitions.
7. Publish normalised events into HakiOS's common input queue.
8. Boot iOS and test the actual interface.

This is preferable to immediately starting the entire driver and trying to debug power, I²C, protocol parsing and iOS input at the same time.

### Treat logs as evidence

A line showing that a driver started is not proof that the hardware works. A successful I²C ACK is not proof that the controller reports contacts. A successful contact read is not proof that iOS receives the events.

Each layer needs its own evidence:

- Power request completion for the regulator.
- ACK and clean bus diagnostics for I²C.
- PDT / F01 / F12 information for RMI4 discovery.
- Contact transitions for the physical panel.
- Actual Settings / Control Center navigation for end-to-end iOS input.

### Preserve source and generated-file boundaries

Maintain driver source in the device package. Treat generated XNU trees, object files and packaged images as build products. Do not accidentally commit generated copies instead of the canonical source.

### Avoid fake device identities

The Enchilada hardware driver should identify and describe the OnePlus 6 / Synaptics hardware. It should use HakiOS's generic input interface. It should not be renamed to impersonate the POCO X5 Pro or another device merely to make a common input path find it.

### Keep hardware features independent

Touch input, display brightness, GPU acceleration, Wi-Fi, audio and buttons are separate pieces of hardware integration. A failure in brightness should be investigated in the backlight path, not by changing the touchscreen driver that already works.

## 15. Next steps

Suggested order after preserving the current working state:

1. **Back up the working source and kernel.** Keep a copy of the exact source revision and boot arguments that produced the successful iOS touch test.
2. **Capture a clean end-to-end boot log.** Include loader startup, XNU startup, touch-driver startup and the userland injector's startup messages. Remove personal identifiers before publishing logs.
3. **Verify gestures more systematically.** Test tap, hold, slow movement, fast movement, release, edge swipes and a deliberate two-finger interaction. Record what works and what does not.
4. **Check touch coordinate orientation and calibration.** Confirm all four screen edges and corners map correctly. Verify that the reported coordinate range matches the active display orientation.
5. **Investigate brightness separately.** Trace the iOS brightness request to the HakiOS backlight implementation and confirm the panel's DCS / backlight path for the OnePlus 6.
6. **Investigate UI performance separately.** Determine whether the current slow UI is due to software rendering, frame pacing, framebuffer copies, CPU frequency or another bottleneck. Do not assume the GPU is responsible without measurements.
7. **Validate buttons.** Test power and volume events independently if the Enchilada buttons driver is enabled.
8. **Run available checks.** Use the local branch's documented checks and build targets before publishing.
9. **Publish a focused Git commit.** Include only required source, device configuration, documentation and loader changes. Exclude backups and generated artefacts.
10. **Document remaining gaps honestly.** Mark untested hardware as untested rather than claiming it works.

---

## 16. Milestone summary

The project moved from an experimental OnePlus 6 boot path with unreliable USB communication to a working U-Boot-based entry path, then through Qualcomm regulator power-up, GENI I²C initialisation, Synaptics RMI4 discovery and live touch contact polling.

The final breakthrough was booting iOS normally and discovering that the existing HakiOS input bridge already consumed the events published by the Enchilada driver. Settings and Control Center could be navigated with the phone's physical touchscreen without duplicating the driver or modifying the injector.

**Current headline result: iOS 16.5 boots on the OnePlus 6, and basic physical touchscreen navigation works.** Brightness control, performance, multitouch validation and the remaining hardware integrations are still separate tasks.

## Adreno 630 port architecture audit

- Audited HakiOS's existing Adreno 642L backend.
- Audited the HakiosGPU IOKit user client.
- Confirmed the user client calls a low-level hakios_gpu_* interface.
- The user client already handles buffer allocation, IOSurfaces,
  mappings, MSM DRM requests, submissions and fences.
- The existing hardware backend is specific to the POCO X5 Pro
  Adreno 642L and its A660 firmware.
- Enchilada uses Adreno 630, chip ID 0x06030001.
- Enchilada DTB reports highest-bank-bit 15 and UBWC mode 2.
- Fajita uses a different SweetGPU/NativeAdreno user-client architecture.
- Decision: preserve HakiOS's existing HakiosGPU service and
  implement a new A630 hardware backend behind its existing interface.
- Proposed backend: drivers/gpu/hakios.adreno630.c
- Keep the existing Adreno 642L backend untouched.

Next:
1. Separate the shared GPU IOKit service in drivers/gpu/conf.
2. Create the A630 backend skeleton.
3. Port the A630 power, clock, GMU and SMMU initialization.
4. Implement the HakiOS GPU backend interface.
5. Test GPU command submissions and fences.

### First hardware test

- **Date:** November 28, 2026
- **Device:** OnePlus 6 (enchilada)
- **SoC:** Qualcomm Snapdragon 845 (SDM845)
- **GPU:** Adreno 630
**Branch:** `gpu-a630-prototype`

Alpha 0.1 successfully compiled and linked into the XNU kernel.

- AArch64 driver compilation passed.
- Kernel Mach-O binary generated.
- Kernel size: approximately 15 MB.
- SHA-256: `21d53d7da35c95a8e1a0cab1a47b554aab562d454724197e31c2f707757bc825`
- Build exited with status 2 during XNU kext symbol-set validation. The kernel binary was nevertheless generated.

### GCC read-only diagnostic: PASSED

Boot arguments included:

`adreno=1`

The driver successfully discovered the GPU resources from the Enchilada device tree:

| Resource | Address |
|---|---:|
| GPU | `0x05000000` |
| GMU | `0x0506A000` |
| SMMU | `0x05040000` |
| GPUCC | `0x05090000` |
| Chip ID | `0x06030001` |

GCC register observations:

| Register | Offset | Value |
|---|---:|---:|
| GPU AHB clock | `0x71004` | `0x00000001` |
| GPU MEMNOC GFX clock | `0x7100C` | `0x80004220` |
| GPU SNOC DVM GFX clock | `0x71018` | `0x80000001` |
| DDRSS GPU AXI clock | `0x44038` | `0x00000000` |
| GPU IREF clock | `0x8C010` | `0x00000001` |
| GPU VS clock | `0x7A04C` | `0x80000000` |
| PLL vote register | `0x52004` | `0x01601D7B` |

The GPU AHB register indicated that its bus was on.

**Important:** These were read-only GCC clock-controller observations. The driver did not access or initialize the Adreno 630 3D core.

No GPU, GMU, SMMU, power, clock, firmware or TrustZone writes were performed.

### Boot outcome

The kernel successfully reached BSD initialization and executed the A630 diagnostic.

The boot subsequently panicked:

`Process 1 exec of /sbin/launchd failed, errno 2`

This indicates that `launchd` was missing from the active root filesystem. The iOS userspace did not start. This is separate from the successful GPU diagnostic.

### Current implementation status

- [x] A630 backend added.
- [x] Shared GPU service integration.
- [x] Driver compiles.
- [x] Kernel links and generates a Mach-O binary.
- [x] Enchilada GPU resources discovered.
- [x] GCC read-only register survey.
- [ ] GPUCC read-only diagnostics.
- [ ] GPU power sequencing.
- [ ] Clock initialization.
- [ ] GMU initialization.
- [ ] SMMU initialization.
- [ ] GPU firmware loading.
- [ ] Command processor initialization.
- [ ] GPU memory and submission tests.
- [ ] Mesa Freedreno integration.
- [ ] OpenGL ES acceleration.

### First test log

`logs/205309-run.log`

Local copy:

`~/enchilada-a630-alpha01.log`

### Next milestone

Investigate and validate GPUCC read-only register access before attempting any hardware initialization or power-state changes.

## 2026-11-29: Alpha 0.3, First Successful Adreno 630 CX Power-On

**Status: SUCCESSFUL FIRST HARDWARE POWER-ON**

Alpha 0.3 successfully powered on the Snapdragon 845 Adreno 630 CX power domain on the OnePlus 6 (enchilada).

This is the first confirmed hardware power-domain transition in the Enchilada Adreno 630 port. Previously, Alpha 0.1 and Alpha 0.2 only performed read-only GCC and GPUCC register surveys.

### Alpha 0.3 changes

- Removed the redundant short GPUCC register survey.
- Retained the complete 15-register GPUCC survey.
- Reworked the old GPUCC reader into a mapping preflight.
- Reused the existing GPUCC mapping in the CX power-on helper.
- Added stage 3 for SDM845 CX GDSC power-domain bring-up.
- Added GDSC wait-field configuration and read-back verification.
- Added a bounded power-on status poll with a 2,000 µs timeout.
- Kept GX, GMU clocks and firmware, SMMU configuration, and GPU execution disabled.

### Build result

Ran `make kernel`.

The following operations succeeded:

- `CC hakios.a630.o`
- `LD mach.development.bcm2837.unstripped`
- Kernel image generation and stripping.
- The build script produced `hakios-kernel`.

The build script ultimately returned exit status 2 because the XNU kext symbol-set checks failed (`Libkern.symbolset`, `IOKit.symbolset`, and `Private.symbolset`, among others).

The generated kernel was verified to contain the Alpha 0.3 version strings and stage 3 diagnostic string using:

```bash
strings hakios-kernel | grep -E 'alpha 0.3|stage 3/3'
```

**Build qualification:** The kernel compiled and linked, but the overall build did not finish with exit status 0 because of the downstream symbol-set validation failures.

### Hardware test

Date: 2026-11-29

Device: OnePlus 6, `enchilada`, Snapdragon 845, Adreno 630.

Boot method: XNULOADER with U-Boot, RAM boot. No partitions were flashed.

Boot argument:

```text
adreno=3
```

The actual boot log is:

```text
logs/095744-run.log
```

The driver confirmed:

```text
a630: Enchilada Adreno 630 alpha 0.3, requested stage=3
a630: CX-only power mode: stage 3 writes CX GDSCR; GX, GMU clocks, SMMU, firmware and TrustZone remain untouched
```

### CX GDSC register results

Initial register readings:

| Register | Address | Initial value |
|---|---:|---:|
| CX GDSCR | `0x106c` | `0x00222001` |
| CX HW status/control | `0x1540` | `0x00005ff4` |

The driver configured the CX GDSC wait fields:

```text
old=0x00222001
new=0x00288001
mask=0x00fff006
```

Configuration read-back succeeded:

```text
CX GDSCR configuration read-back = 0x00288001
```

The driver then cleared `SW_COLLAPSE` to request CX power-on.

Final register readings:

| Register | Address | Final value |
|---|---:|---:|
| CX GDSCR | `0x106c` | `0xf8288000` |
| CX HW status/control | `0x1540` | `0x80001fe0` |

Bit 31 was set in both final readings. The driver observed the expected power-on status before the 2,000 µs timeout.

The actual hardware log reported:

```text
a630: CX GDSCR after request = 0xf8288000
a630: CX HW status after request = 0x80001fe0
a630: CX power domain is ON; GX, GMU clocks, firmware, SMMU and GPU execution remain untouched
a630: stage 3 complete; CX is on, all later GPU stages remain disabled
```

### What this proves

- The Alpha 0.3 kernel executed on the physical OnePlus 6.
- The GCC GPU configuration AHB gate was accessible.
- The GPUCC register mapping worked.
- The CX GDSC timing configuration was accepted and read back.
- The CX power-on request succeeded.
- Hardware status confirmed that CX reached the ON state.
- The driver completed stage 3 without reporting a power-on timeout.

This is a genuine hardware power-domain transition, not just a successful compilation or register read.

### Remaining limitations

This milestone does not establish that the complete Adreno 630 GPU is operational.

The following remain unimplemented or disabled:

- GX power-up.
- GMU initialization and firmware loading.
- GPU clocks and PLL configuration.
- SMMU initialization.
- GPU memory management and command submission.
- OpenGL ES acceleration through Mesa Freedreno.
- HakiOS Metal support.

The test has succeeded once. Repeated power-on tests after complete power cycles are still needed before treating CX bring-up as stable.

### Next milestone

**Alpha 0.4: CX stability and clock preparation.**

Priorities:

1. Repeat the CX power-on test after a full device power cycle.
2. Capture and compare GPUCC/GCC register values before and after CX activation.
3. Verify the CX power state remains stable.
4. Investigate the board-specific requirements for GX and GMU initialization.
5. Keep GPU execution disabled until the power and clock dependencies are understood.

**Milestone achieved: First successful Adreno 630 CX power-domain activation on OnePlus 6.**

# Enchilada Adreno 630 Bring-up, Alpha 0.4

**Date:** 2026-11-29
**Device:** OnePlus 6, Snapdragon 845, Adreno 630
**Driver:** `drivers/gpu/hakios.a630.c`

## Goal

Add a CX power-domain stability test and post-power hardware snapshots.

Alpha 0.4 retains the successful Alpha 0.3 stage 3 implementation and introduces stage 4.

## Stage 3: CX power-domain bring-up

The driver configures the CX GDSC timing fields and requests the CX power domain to turn on.

Observed hardware values:

| Register | Value |
|---|---:|
| Initial CX GDSCR | `0x00222001` |
| Configured CX GDSCR | `0x00288001` |
| GDSCR after power request | `0xf8288000` |
| CX hardware status/control | `0x80001fe0` |

The driver successfully confirmed that the CX power domain was ON.

## Stage 4: CX stability test

Stage 4 performs 100 consecutive read-only checks, spaced 10,000 microseconds apart.

Each sample checks the CX power state and confirms that the software collapse request remains cleared.

**Result: 100/100 samples passed.**

The CX domain remained ON for the entire sampling period.

## Post-CX GPUCC snapshot

All 15 GPUCC registers were read successfully.

| Register | Value |
|---|---:|
| `cx_gdscr` | `0xf8288000` |
| `cx_hw_ctrl` | `0x80001fe0` |
| `gx_gdscr` | `0x00222001` |
| `gx_clamp_io` | `0x00000001` |
| `gx_sw_reset` | `0x00000000` |
| `pll1_mode` | `0x00000000` |
| `pll1_multiplier` | `0x00000000` |
| `gmu_rcgr_cmd` | `0x80000000` |
| `gmu_rcgr_src` | `0x00000000` |
| `cxo_aon_cbcr` | `0x00000000` |
| `gx_gmu_cbcr` | `0x80000000` |
| `ahb_cbcr` | `0x00000001` |
| `cx_gmu_cbcr` | `0x80004220` |
| `cxo_cbcr` | `0x00000001` |
| `smmu_vote_cbcr` | `0x80000000` |

## Post-CX GCC snapshot

All six GCC registers were successfully read in the corrected Alpha 0.4.1 test.

The values are recorded in the Alpha 0.4.1 note.

## Important limitations

Alpha 0.4 does **not** initialize the complete GPU.

It does not:
- Enable GX.
- Start the GMU.
- Configure or enable GPU execution clocks.
- Initialize the SMMU.
- Load GPU firmware.
- Submit GPU commands.

Stage 4 is read-only. Stage 3 performs the CX power-domain configuration and power request.

## Initial issue

The first Alpha 0.4 implementation mapped too small a GCC MMIO range. Its post-power snapshot attempted to read `gpu_iref_clk` at offset `0x8c010`, outside the mapped range.

This caused a kernel data abort. The issue was corrected in Alpha 0.4.1.

## Result

**Alpha 0.4 stage 4 passed on the physical OnePlus 6.**

The CX domain remained powered for all 100 samples, and all 15 GPUCC registers were readable.

The GCC mapping bug was addressed in Alpha 0.4.1.

# Enchilada Adreno 630 Bring-up, Alpha 0.4.1

**Date:** 2026-11-29
**Device:** OnePlus 6, Snapdragon 845, Adreno 630
**Driver:** `drivers/gpu/hakios.a630.c`

## Purpose

Alpha 0.4.1 is a bug-fix release for Alpha 0.4.

It fixes an out-of-range GCC MMIO read discovered during the first physical Alpha 0.4 test.

## Bug

The Alpha 0.4 stage 4 function mapped GCC using:

```c
const vm_size_t gcc_size = (vm_size_t)0x00080000;
```

However, the post-CX GCC snapshot also reads:

```c
gpu_iref_clk offset=0x8c010
```

The register offset was outside the mapped range.

This caused a kernel data abort while the driver was collecting its post-power snapshot.

## Fix

The GCC mapping size was increased to `0x001f0000` inside `a630_alpha04_cx_stability()`.

```c
const vm_size_t gcc_size = (vm_size_t)0x001f0000;
```

The physical mapping base remains `0x00100000`.

This allows the mapping to cover all six GCC snapshot registers, including `gpu_iref_clk` at offset `0x8c010`.

A source backup was saved as:

`drivers/gpu/hakios.a630.c.alpha04-gcc-range.bak`

No additional GPU register writes or hardware initialization stages were introduced.

## Physical hardware test

The corrected kernel was booted on the OnePlus 6 using:

```text
adreno=4
```

### CX stability

```text
a630: checking CX POWER_ON for 100 samples, interval=10000 us
a630: CX remained ON for all 100 samples
```

**Result: PASS, 100/100 samples.**

### GPUCC snapshot

All 15 post-CX GPUCC register reads completed successfully.

The CX power state remained:

```text
CX GDSCR:      0xf8288000
CX HW status:  0x80001fe0
```

GX remained unpowered:

```text
GX GDSCR:      0x00222001
GX clamp I/O:  0x00000001
```

### GCC snapshot

All six post-CX GCC reads completed successfully:

```text
gpu_memnoc_gfx_clk  = 0x80004220
gpu_snoc_dvm_gfx_clk = 0x00000001
ddrss_gpu_axi_clk   = 0x80000000
gpu_iref_clk        = 0x00000001
gpu_vs_clk          = 0x80000000
gpu_pll_vote        = 0x01601d7b
```

The previously failing `gpu_iref_clk` read now succeeds.

The driver reported:

```text
a630: Alpha 0.4 complete; no clock, GX, GMU, SMMU, firmware, or GPU-execution writes performed
a630: stage 4 complete; CX stability checks and read-only snapshots passed
```

## Boot outcome

After the GPU test completed, XNU continued booting.

The following operations succeeded:
- BSD initialization.
- RAM disk mounting.
- CPU initialization.
- Touchscreen initialization and polling.
- GPU stage 4.
- Post-CX GPUCC and GCC snapshots.

The eventual panic occurred when XNU tried to execute `/sbin/launchd`:

```text
panic: Process 1 exec of /sbin/launchd failed, errno 2
```

`errno 2` indicates that the executable could not be found.

This is a missing init executable in the boot environment. It is not a GPU driver failure.

## CPU observation

This test used `cpus=4`.

The kernel registered and brought all four requested processors online:

```text
GenericARMPE: 4 of 4 processors are running
```

This confirms the four-CPU configuration works. It does not test configurations with more than four CPUs.

## Version string discrepancy

The runtime banner still reports:

```text
Enchilada Adreno 630 alpha 0.3
```

This is a stale version string. The Alpha 0.4 stage 4 implementation was present and executed successfully, as confirmed by the stage 4 and Alpha 0.4 completion messages.

## Result

**Alpha 0.4.1 successfully fixes the Alpha 0.4 GCC mapping bug.**

The physical device completed the entire CX stability test and all post-power register snapshots.

The CX power domain remained ON throughout the 100-sample test.

GX, GMU, SMMU initialization, firmware loading, and GPU command execution remain future work.

**Next milestone:** Investigate the remaining GPU power and initialization sequence, especially GX and GMU, before attempting actual GPU execution.

# Enchilada Adreno 630 Bring-up, Alpha 0.6 and Future Roadmap

**Date:** 2026-11-29
**Device:** OnePlus 6 (enchilada), Snapdragon 845, Adreno 630
**Driver:** `drivers/gpu/hakios.a630.c`

## Alpha 0.6: Stage 7 completed

Alpha 0.6 successfully completed the first physical Enchilada RSCC/RPMh register survey.

The test followed a complete device power cycle and executed all seven stages.

### Results

| Stage | Result |
|---|---|
| Stage 1: GCC survey | PASS |
| Stage 2: GPUCC survey | PASS |
| Stage 3: CX power activation | PASS |
| Stage 4: CX stability | PASS, 100/100 samples |
| Stage 5: GMU support clocks | PASS |
| Stage 6: GMU counter | PASS |
| Stage 7: RSCC/RPMh survey | PASS |

### Stage 6: GMU counter

The GMU always-on counter measured:

```text
before       = 0x186c1ef
after        = 0x189fbc4
delta        = 211413
elapsed_ns   = 11011354
rate_hz      = 19199546
```

This confirms that the counter runs near its expected 19.2 MHz frequency.

### Stage 7: RSCC register survey

The Enchilada RSCC window was successfully mapped inside the existing GMU mapping.

| Register | Offset | Value |
|---|---:|---:|
| RSC status 0 | `0x0010` | `0x00000000` |
| PDC slave ID | `0x002c` | `0x00000001` |
| Sequence busy | `0x0404` | `0x00000000` |
| Sequence memory 0 | `0x0600` | `0x00000000` |
| TCS0 status | `0x0d18` | `0x00000001` |
| GMU RSCC control ACK | `0x24c20` | `0x00000000` |

RSCC mapping:

```text
GMU physical base:       0x0506a000
RSCC physical base:      0x0508d000
GMU-relative offset:     0x00023000
RSCC window size:        0x00002000
```

The sequencer reported itself as awake, and the sequence-busy register reported no active sequence.

No RSCC request, RPMh command, PDC programming, or register write was performed by Stage 7.

### Additional RPMh observation

The Enchilada touchscreen driver independently completed three RPMh TCS0 requests during the same boot.

The requests configured LDO28 voltage, mode, and enable state. All three commands completed successfully and TCS0 was reclaimed.

This confirms that the board's RPMh TCS0 command path can complete real requests. It does not independently prove that the GPU's RSCC/PDC path is operational.

### Boot outcome

All seven GPU diagnostic stages completed successfully.

XNU subsequently reached BSD initialization completion and attempted to execute `/sbin/launchd`. The eventual panic was caused by the missing executable in the test ramdisk.

The panic occurred after Stage 7 and was not a GPU initialization failure.

### Alpha 0.6 result

**Milestone achieved: First successful Adreno 630 RSCC/RPMh register survey on the physical OnePlus 6.**

CX activation, CX stability, GMU support


## Adreno 630 GPU Bring-up: Alpha 0.9.9C

**Last updated: December 1, 2026**

### Current Status

The OnePlus 6 (enchilada, Snapdragon 845, Adreno 630) has successfully executed GPU-rendered 2D graphics using the custom HakiOS XNU driver.

The GPU is initialized, its firmware is running, the command processor executes submissions, and GPU-rendered images have been successfully presented on the physical AMOLED display.

This is the first confirmed on-device 2D rendering milestone for the Enchilada Adreno 630 implementation.

### Stage 17: GPU Execution

Stage 17 established the working GPU execution environment.

Verified components:

- Snapdragon 845 GPU power-domain initialization.
- GMU firmware startup.
- HFI initialization and successful message acknowledgements.
- Enchilada-specific ZAP firmware authentication and startup.
- SQE firmware loading.
- GPU command processor initialization.
- Secure-mode exit.
- Successful CP memory-write operation.
- GPU memory mapping through SMMU SID0/CB0.

The command processor successfully wrote and verified the sentinel value `0x600dc0de`.

### Stage 18A: Display Reconnaissance

Alpha 0.9.9A collected display information without modifying display hardware.

Detected framebuffer configuration:

| Property | Value |
|---|---|
| Physical resolution | 1080 × 2280 |
| Framebuffer base | 0x9D400000 |
| Row pitch | 4320 bytes |
| Pixel depth | 32-bit |
| Pixel format model | BGRA |

The runtime device tree still identifies the Apple platform as D22AP, which is expected for the currently loaded Apple device tree.

### Stage 18B: First GPU-Rendered Frame

Alpha 0.9.9B successfully rendered a full-screen test image using the Adreno 630 2D blitter.

The frame contained three horizontal color bands:

- Orange.
- White.
- Blue.

The GPU rendered into a mapped offscreen buffer. Pixel readback confirmed the expected colors, and the image was successfully presented using `MiniIOMobileFramebufferShow()`.

The image was visibly displayed on the actual OnePlus 6 panel.

A configurable display hold was also introduced through `adreno_18b_hold_frames`.

### Stage 18C: 256-Color Test

Alpha 0.9.9C successfully rendered a 256-color rainbow gradient and a 256-level grayscale gradient.

Rendering configuration:

- Physical output: 1080 × 2280.
- GPU target stride: 4352 bytes.
- Total blits: 513.
- CP submission batches: 6.
- Maximum batch size: 96 drawing operations.
- GPU target IOVA: 0x02000000.

The test includes:

1. 256 distinct HSV rainbow hues.
2. All 256 grayscale intensity levels.
3. Black background and margins.
4. GPU-buffer readback verification.

**All 512 color samples passed verification.**

The CP ring completed all six batches successfully. GPU readback confirmed the expected color values, and the resulting frame was presented on the physical display.

The user confirmed that both gradients appeared visually correct, with clean transitions and no visible color-level failures.

The image was held for 180 display refresh periods, approximately three seconds at 60 Hz.

### Display and Framebuffer Notes

The GPU currently renders into an offscreen buffer. The existing XNU framebuffer presentation path handles displaying the result.

This does not yet constitute a complete DPU/DSI driver or direct GPU scanout implementation.

A separate visual artifact has been observed while loader or kernel text is being drawn. Some portions of the display can temporarily appear corrupted during text updates, but the image returns to normal after text output stops.

A few stray pixels have also appeared near the bottom edge. These issues are currently suspected to involve framebuffer or console handling and have not been independently diagnosed.

### Current Limitations

- No complete user-space GPU backend is enabled.
- No working OpenGL ES or Metal acceleration path has been demonstrated.
- Direct DPU scanout has not been implemented.
- 3D rendering has not yet been attempted.
- GPU integration with iOS remains a separate experimental development track.

### Upcoming Development

| Milestone | Objective |
|---|---|
| Stage 18D | Render a recognizable red Apple silhouette using 2D shapes |
| Stage 18E | Render moving objects using successive GPU frames |
| Stage 18F | More complex 2D scenes and compositions |
| Stage 19 | Initial 3D rendering experiments |
| Stage 18ZA | Separate experiment for exposing the GPU to iOS through an appropriate kernel interface |

The planned 2D Apple test will use the OnePlus red color scheme.

The iOS integration experiment will remain separate from the main GPU bring-up stages until the rendering foundation is sufficiently developed.

### Achievement Summary

The Enchilada Adreno 630 is no longer limited to register probing, firmware initialization, or command-processor validation.

It has successfully rendered and displayed real graphics on physical hardware using a custom XNU-based driver.

**Stage 18C is confirmed working on the OnePlus 6.**

## Stage 18F: Integrated 2D GPU Showcase (Alpha 0.9.9F)

**Status: SUCCESSFUL ON PHYSICAL ONEPLUS 6 (ENCHILADA)**

Tested: December 1, 2026  
GPU: Qualcomm Adreno 630  
SoC: Snapdragon 845 (SDM845 v2.1)  
Display: 1080 × 2280  
GPU clock: 414 MHz, DCVS acknowledged successfully.

### Implemented functionality

Stage 18F combines the previously validated 2D rendering stages into one integrated GPU demonstration.

The scene includes:

- 256-step HSV colour ramp.
- 256-level grayscale ramp.
- Original red apple silhouette from Stage 18D.
- Multiple circles and rings.
- Triangles and diamond geometry.
- 24 × 6 checkerboard.
- Nested rectangles.
- Crosshair.
- Moving orange disc animation.

### Hardware execution results

- 3,035 static scene drawing operations.
- 32 CP-ring batches.
- Maximum batch size: 2,991 words.
- CP ring capacity: 8,192 words.
- 32 animation frames successfully rendered.
- Pixel readback verification passed.
- Native-resolution framebuffer presentation succeeded.
- Existing GMU, HFI, ZAP, SMMU and CP initialization retained.

The implementation uses the established Enchilada Adreno 630 solid-colour 2D blitter. No experimental 3D commands or new PM4 packet types were introduced.

### Hardware test log

```text
Alpha 0.9.7: requested GPU clock 414 MHz, DCVS return=0

Alpha 0.9.9F: scene preflight passed,
draws=3035 batches=32 max_batch_words=2991 ring=8192 words

Alpha 0.9.9F: composite scene verified,
draws=3035 batches=32

Alpha 0.9.9F: moving-disc frame 1/32,
readback passed

...

Alpha 0.9.9F: moving-disc frame 32/32,
readback passed

Alpha 0.9.9F: all scene checks and 32 animation
frames passed

Alpha 0.9.9F: Stage 18F complete;
no new PM4 packet types or 3D operations used
```

### Boot status

The GPU diagnostic completed successfully. XNU subsequently reached `bsd_init: done`.

The later boot failure was:

```text
Process 1 exec of /sbin/launchd failed, errno 2
```

This is the existing missing-userspace-launchd issue and is separate from GPU rendering.

Some display artifacting remains during console and loader logging. Debug console arguments were still enabled during this test.

### Limitations

Stage 18F does not implement:

- 3D rendering.
- OpenGL or OpenGL ES.
- A userspace GPU communication backend.
- A complete IOKit GPU service.

### Next milestone

**Stage 19: Initial 3D GPU rendering.**

The next development phase will investigate the Adreno 630 3D pipeline, beginning with basic geometry and progressively adding vertex processing, shaders, rasterization and depth testing.

Stage 20 will focus on connecting iOS userspace to the GPU through a reusable kernel interface.

