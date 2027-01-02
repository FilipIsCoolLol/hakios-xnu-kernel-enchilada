#!/usr/bin/env bash
set -euo pipefail

ROOT=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
BUILD=${HAKIOS_MIGRATION_BUILD:-"$ROOT/../hakios-migration-build"}
case "${1:-metal}" in
    metal)
        LOADER=$BUILD/loader-test/enchilada-12377-ramboot.img
        IMAGE=$BUILD/loader-test/gpu-cadence-20261226/flashboot-syncfix.apfs
        PAYLOAD=$BUILD/loader-test/gpu-cadence-20261226/payload-metal-torch.bin
        ;;
    opengl)
        LOADER=$BUILD/loader-test/enchilada-12377-ramboot-storage.img
        IMAGE=$BUILD/loader-test/metal-submit-20261227/flashboot-submit.apfs
        PAYLOAD=$BUILD/loader-test/metal-ufs-motion-20261227/opengl-ufs-vbl-deadline-bt8.bin
        ;;
    power)
        LOADER=$BUILD/loader-test/enchilada-12377-ramboot-fastboot.img
        IMAGE=$BUILD/loader-test/metal-submit-20261227/flashboot-submit.apfs
        PAYLOAD=$BUILD/loader-test/ios-services-test/services-ios16-power-scaling.bin
        ;;
    *)
        echo "Usage: $0 [metal|opengl|power]" >&2
        exit 2
        ;;
esac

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
echo "Migrated ${1:-metal} boot started."
