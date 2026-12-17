# OnePlus 6 charge gain and panel brightness: 2026-12-05

## Confirmed observations

- iOS shows a charging symbol, while the owner has not seen the displayed battery percentage rise. A symbol means the UI believes external power is attached; it does not measure net current into the cell.
- The older `logs/231335-run.log` recorded bq27411 readings at 36%: `I=-76`, `-123`, and `-110 mA`, with remaining capacity falling from 734 to 732 mAh. The log does not establish whether a charger was attached during those readings.
- `logs/171600-run.log.live` ends about three minutes after boot and has no bq27xxx line. It cannot prove the gauge failed: early kernel logging is suppressed and that run ended before the older run's first visible gauge sample.
- The OxygenOS 11 device tree selects `dsi_samsung_sofef00_m_cmd_display`, with `bl_ctrl_dcs` and a 1023 maximum brightness level. The panel-on sequence includes DCS `0x53 0x20` (brightness control). DSI0 is at `0x0ae94000`, and the reserved continuous splash region is `0x9d400000` through `0x9f7fffff`.
- The current Enchilada tree had no driver that sent DCS brightness commands and no iOS slider bridge. The OnePlus 6T port contains both, but its hardware path must be checked on this phone.

## Changes prepared in source

- The bq27xxx monitor now logs signed battery current, remaining mAh, USB online status, PMIC charge state, current limit, charge enable command, and charger status 2 during early sampling. Its SMB2 access remains read-only. If the PMIC reports battery overvoltage, the power source no longer reports charging.
- `drivers/gpu/hakios.dsibl.c` adapts the 6T DSI command path to the OnePlus 6 panel. It is compiled for Enchilada but off by default. `dsibl=1` reads DSI controller state only; `dsibl=2` enables the brightness sysctl and DCS command writes. `dsibl_test=1` additionally requests a visible brightness sequence, and only has an effect with `dsibl=2`.
- The `userland/src/inject.c` CoreBrightness bridge is enabled only when the kernel reports `kern.hakios.dsibl_mode=2`. It maps iOS's `DisplayBrightness` setting to `kern.hakios.brightness`. The standalone library compiles, but it is **not in an APFS image** until an image build is authorized with the owner's parameters.

## What the next owner-run test needs to establish

1. With the phone plugged in, collect several `bq27xxx:` samples at least 30 seconds apart. Positive current and increasing remaining mAh confirm that the cell is taking charge; a flat displayed integer percent can lag that movement. Negative current or falling mAh means it is losing charge despite the symbol. Check `usb_online`, `charge_state`, `icl`, `enable`, and `status2` from the same readings to narrow the cause.
   `icl` is an input **limit**, not measured current. PMI8998 charger states 0–4 are charge phases, 5–6 are terminate/inhibit, and 7 is disabled. `status2` bit 5 indicates battery overvoltage. The raw `enable` and `cfg2` bytes help show which charge control mode firmware left active.
2. Try `dsibl=1` first and inspect the controller version, control state, command DMA state, and panel image. Only after the probe looks compatible should `dsibl=2` and optionally `dsibl_test=1` be tested for visible brightness changes.
3. If the DSI test succeeds, place the compiled iOS shim in the userland image using the owner's specified APFS build parameters. Then test the slider. No image was rebuilt as part of this source change.

## Latest live boot check — 2026-12-05

- `logs/181506-run.log.live` includes `dsibl=2` in the kernel command line and reaches iOS, but it contains no `dsibl:` output. iOS also logs that it cannot find its backlight service. The kernel binary contains the DSIBL code, so the next kernel now prints whether `hakios_dsibl_init()` ran and whether it parsed the boot argument.
- The DSI probe is now called before the long GPU bring-up. This makes its first diagnostic available early and distinguishes a missing/zero boot argument from a mapping or controller problem.
- The brightness hook in `userland/src/inject.c` was compiled successfully earlier, but the staged `userland/root/lib/libhakios.dylib` was older than that build. The updated hook is staged there now for a later userland image build. It still requires `dsibl_mode=2` and is not installed on the phone until the owner builds and loads an APFS image.
- No APFS image was built or installed, and the phone was not operated.

## Limits

- Battery current and remaining capacity have not yet been measured with the new diagnostic code on this phone. No charge current or voltage setting should be changed based on the charging icon alone.
- The OnePlus 6 DSI command path has not yet been tested on hardware; the 6T's source and the shared SDM845 addresses are evidence for the implementation, not proof it works on this panel.
- This task does not rebuild or install `system.apfs` or `root.apfs`, and it does not boot the phone.

References: local `/media/filip/BuildDrive/enchilada-oos11.fdt`; local `hakios-fajita-new/hakios-xnu-kernel/drivers/gpu/hakios.dsibl.c`; [Linux qcom_smbx charger driver](https://github.com/torvalds/linux/blob/master/drivers/power/supply/qcom_smbx.c).


## Charger-control implementation — 6 December 2026

The new kernel extends `hakios.enchilada_bq27xxx.c` with a PMI8998 SMB2 controller.
The portable policy is in `drivers/power/hakios.enchilada_charger.h`; its physical
SPMI writes are restricted to the CHGR, USB and MISC peripherals, only when their
arbiter channel belongs to AP execution environment 0. Shared SPMI locking,
bounded completion polling and read-back verification protect each ordinary write.
No protected register is assumed writable merely because an observer read worked.

The root.apfs Enchilada hardware service enables `kern.hakios.smb2_control=1`.
The gauge poll applies the policy only with valid temperature and voltage readings.
No VBUS disables managed charging. Temperatures below 0 or at least 42 degrees C,
invalid voltage, battery thermistor/hard-temperature/overvoltage/safety faults, or
failed transfers request disable. Configuration selects software charge enable,
1 A battery-current limit, hard JEITA, unsuspended USB input, and enables charging
last. USB input stays at 500 mA for unknown/SDP sources; only completed APSD
identification as CDP/DCP permits 1.5 A input. Hardware voltage and thermal
thresholds are retained. The existing watchdog is serviced rather than disabled.
There is no DASH/PD fast-charge implementation. A busy phone may still discharge
on a 500 mA computer port if its load exceeds the available input power.

The existing IOPMPowerSource publication continues to use physical charger state
and gauge readings, rather than claiming charge success from a command write.
On controlled kernel return managed charging is disabled; that avoids leaving a
software-managed session unserviced in the loader. No cable or USB protocol change
has been applied to the live phone in this task.

At the initial SSH check, the phone reported 11%, 3493 mV, -1320 mA, 37.75 C,
charger disabled and no USB power. The owner explicitly confirmed **no USB cable
was connected**. These measurements establish discharge while unplugged, not a
failed charging test. The next SSH attempt timed out, so there is no newer live
reading and no charging success claimed for the new build.

New diagnostics under `kern.hakios`: `smb2_control`, `smb2_policy_state`,
`smb2_requested_input_ma`, `smb2_write_errors`, `smb2_last_write_address` and
`smb2_last_write_status`. Policy states: 0 off, 1 configured/enabled, 2 thermal or
invalid gauge bounds, 3 hardware fault, -1 I/O failure. State 1 is **not proof**
of positive battery current. Existing `smb2_charge_state`, `smb2_usb_online`,
`smb2_input_limit_ma`, raw enable/config/status, and gauge current/capacity remain.
The root service records these alongside audio status in
`/private/var/hakios/charging-audio.log` every 20 seconds.

Host policy tests pass, including unplugged/hot/cold/invalid-gauge/fault cases and
failure at every setup write. Kernel compilation and link pass. Physical validation
still needs the matching kernel and updated root.apfs, a connected power source,
and several samples demonstrating positive net current and increasing remaining
mAh. The charge icon alone is insufficient. Neither UFS partitions nor Android
were modified. Startup image rebuilding preserves the existing brightness bridge,
GPU, Wi-Fi, Bluetooth, touch, buttons, flashlight, SSH and Procursus persistence.
