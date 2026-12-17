# Fix SnowBoard “Select Theme” crashing on HakiOS

This procedure applies to the OnePlus 6 HakiOS build that uses the rootless
SnowBoard app and the port's `kern.exec_inject` mechanism. It fixes the crash
that occurred when opening **Select Theme**. It does not install SnowBoard or a
theme.

## What failed

The app opened, and icon radius and label settings worked, but tapping
**Select Theme** ended the app. The trace in
`logs/20261206-snowboard-theme-picker.log` recorded an
`NSInvalidArgumentException` from `SnowboardPrefs`: a missing string was passed
to a format operation. The missing format belonged to `SnowBoardLocalisation`,
provided by SnowBoard's helper library. On this port, the standalone SnowBoard
app did not automatically receive that library.

The verified fix is to load
`/var/jb/Library/MobileSubstrate/DynamicLibraries/Snowboard.dylib` into the
`SnowBoard` executable at launch. This restores the localisation class.
The trace then showed `SnowBoardThemeSelectorViewController` opening, and the
Solid Glass 26 icons were subsequently enabled on the phone.

## Apply to a running phone

On the laptop, from the repository root:

```bash
./tools/fix-snowboard-picker.sh
```

The script asks for the phone's **current IP address** and the **root SSH
password**. It does not store the password in the repository or place it on the
SSH command line. The phone must be booted into iOS, on a network reachable
from the laptop, with SSH running and the rootless SnowBoard package installed.
Its IP address can change between boots. After the script succeeds, fully close
SnowBoard and reopen it, then tap **Select Theme**. A reboot or respring is not
needed for the already installed app; the new injection applies at its next
launch.

The script checks for the library and root access, preserves the existing
injection list, avoids adding the entry twice, and confirms that the kernel
accepted the change. It does not edit the phone's files, flash a partition,
install packages or change the selected theme. SSH rejects a changed host key
instead of silently trusting it.

## Keep the fix after reboot

The live `kern.exec_inject` setting lasts for this boot. The repository's
`userland/build.sh` default injection list already contains the SnowBoard
entry, and the generated `root/etc/inject.conf` carries it into an updated
startup image. Use that image on subsequent boots. The SnowBoard package must
also remain present in `/var/jb`; the persistent Procursus snapshot handles
that when enabled and working. An older startup image without the entry may
need this script again after reboot.

## If it still closes

- Confirm the script said **Fix enabled** or **already enabled**, then close
  SnowBoard fully and launch it again. A running process cannot receive a new
  launch-time library.
- If the library is missing, install the rootless SnowBoard package before
  running the script.
- If SSH fails, check the phone's current IP address, Wi-Fi connection and SSH
  service. An old address from another boot is not reliable.
- If **Select Theme** still crashes with the entry present, save the new crash
  trace; it may be a different failure from the one documented here.

The original investigation and runtime verification are also recorded in
`docs/porting/enchilada-ios16-build-and-boot.md` under “SnowBoard theme picker.”
