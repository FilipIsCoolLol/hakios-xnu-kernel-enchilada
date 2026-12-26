#!/usr/bin/env bash
set -euo pipefail

ROOT=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
BUILD=${HAKIOS_MIGRATION_BUILD:-"$ROOT/../hakios-migration-build"}
LOADER=$BUILD/loader-test/enchilada-12377-ramboot.img
IMAGE=$BUILD/loader-test/gpu-cadence-20261226/flashboot-syncfix.apfs
PAYLOAD=$BUILD/loader-test/gpu-cadence-20261226/payload-metal-torch.bin

for file in "$LOADER" "$IMAGE" "$PAYLOAD"; do
    test -s "$file" || { echo "Missing local boot artifact: $file" >&2; exit 1; }
done
if ! fastboot devices | awk '$1 == "8a77e7d4" { found=1 } END { exit !found }'; then
    echo "Put the OnePlus in standard fastboot after a full reboot." >&2
    exit 1
fi

timeout 25 fastboot -s 8a77e7d4 boot "$LOADER"
timeout 45 fastboot -s xnuloader getvar version
timeout 20 fastboot -s xnuloader oem ramdisk
timeout 120 fastboot -s xnuloader stage "$IMAGE"
timeout 30 fastboot -s xnuloader stage "$PAYLOAD"
timeout 15 fastboot -s xnuloader oem run
echo "Migrated Metal boot started, with the flashlight driver enabled."
