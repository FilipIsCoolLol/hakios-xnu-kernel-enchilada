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
