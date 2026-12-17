# OnePlus 6 charger status and flashlight

## Current implementation

- The existing TI bq27xxx fuel gauge supplies battery level, voltage, current and temperature. The new read-only PMI8998 SMB2 check reads `POWER_PATH_STATUS` and `BATTERY_CHARGER_STATUS_1` from SPMI SID 2. A valid USB power path and charger state are reported through `HakiosBatteryReport()` to `IOPMPowerSource`, which sets external power and charging in iOS. This does not change PMIC charge limits or force charging on.
- The new PMI8998 flash LED v2 driver is specific to OnePlus 6, SPMI SID 3 peripheral D3. The old PM8350C torch driver remains disabled on this board. It controls channels 0 and 1 used by the device tree's rear `led_switch_0`, with a conservative 100 mA per channel cap. The existing `/lib/libhakios.media.dylib` in `root.apfs` connects `/dev/hakios-torch` to iOS's flashlight UI.
- All source changes are in the kernel. The current `system.apfs` and `root.apfs`, including the Wi-Fi, GPU and existing media shim, were not rebuilt or replaced.

## Test order (phone testing belongs to the owner)

1. Boot the new `hakios-kernel` with the usual iOS command and add `torch=1`. This only probes the flash block and reads registers. Check `torch: the module says type 0x18`, arbiter ownership, `smb2: read-only charger channels`, `bq27xxx:` samples, and `smb2: USB online=` in the log.
2. With the phone unplugged and plugged in, check `kern.hakios.smb2_usb_online`, `kern.hakios.smb2_charge_state`, and iOS's charging bolt. The battery gauge must produce samples for the power-source update. An online USB path alone does not prove that the battery current is positive.
3. If the read-only torch probe matches, `torch=2 torch_secs=2` lights both rear channels at up to 100 mA each and turns them off. `torch=3` exposes `/dev/hakios-torch` for iOS Control Center; no LED is enabled until iOS requests it. `torch_max_s` limits continuous operation (default 30 seconds; maximum 120). A fault, failed register read/write, or battery temperature at least 45 C turns it off.

## What remains unconfirmed

- The new charger status and flashlight paths have compiled into the kernel, but have not yet been booted on this handset. Register values and visible iOS behavior must be checked from the next phone log.
- The most recent pre-change iOS log (`logs/162050-run.log.live`) showed `battery: SOC=-1% battery=-1 charger=-1 charging=-1` and no bq27xxx messages. An earlier run (`logs/231335-run.log`) did show bq27411 samples. If the gauge does not start on the next boot, the IOPowerSource path will lack battery updates and the charger indicator needs further work.
- USB charging is observed by reading the SMB2 charger. Charging hardware setup is still owned by the boot firmware/PMIC configuration; this code does not initialize the full charging policy.

Register references: Linux `drivers/power/supply/qcom_smbx.c` for SMB2; Qualcomm Android `drivers/leds/leds-qpnp-flash-v2.c` for the flash LED sequence; the local OxygenOS 11 device tree at `/media/filip/BuildDrive/enchilada-oos11.fdt` for this board's peripheral addresses and channel routing.
