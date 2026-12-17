#!/var/jb/bin/sh
# Run restored bootstrap preparation before allowing its first snapshot.
if /var/jb/bin/sh /var/jb/prep.sh; then
    if [ -f /private/var/run/hakios-procursus.ready ]; then
        /redwood/bin/procursus_store initialized || exit 1
    fi
else
    echo 'procursus: bootstrap preparation failed; snapshot remains unchanged'
    exit 1
fi
# prep.sh has bounded background registration retries. Inspect the resulting paths as well.
(
    sleep 35
    echo 'procursus: application registry after bootstrap restore:'
    /var/jb/usr/bin/uicache -l 2>&1 | /var/jb/usr/bin/grep -E 'procursus/Applications/|/var/jb/Applications/|Error|error'
) &
exit 0
