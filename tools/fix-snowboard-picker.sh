#!/usr/bin/env bash
# Apply the verified SnowBoard theme-picker injection to a running HakiOS phone.
set -euo pipefail

read -r -p 'OnePlus 6 IP address: ' phone_ip
if [[ ! "$phone_ip" =~ ^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
  printf 'Enter an IPv4 address, such as 192.168.255.104.\n' >&2
  exit 2
fi
IFS=. read -r a b c d <<< "$phone_ip"
for part in "$a" "$b" "$c" "$d"; do
  if (( ${#part} > 3 || 10#$part > 255 )); then
    printf 'Invalid IPv4 address.\n' >&2
    exit 2
  fi
done

read -r -s -p 'Root SSH password: ' SNOWBOARD_SSH_PASSWORD
printf '\n'
export SNOWBOARD_SSH_PASSWORD

helper_dir=$(mktemp -d)
trap 'rm -rf -- "$helper_dir"; unset SNOWBOARD_SSH_PASSWORD' EXIT
cat > "$helper_dir/askpass" <<'ASKPASS'
#!/bin/sh
printf '%s\n' "$SNOWBOARD_SSH_PASSWORD"
ASKPASS
chmod 700 "$helper_dir/askpass"

SSH_ASKPASS="$helper_dir/askpass" SSH_ASKPASS_REQUIRE=force DISPLAY=:0 \
  setsid -w ssh -T \
    -o StrictHostKeyChecking=accept-new \
    -o PubkeyAuthentication=no \
    -o PreferredAuthentications=password \
    -o NumberOfPasswordPrompts=1 \
    "root@$phone_ip" 'sh -s' <<'PHONE'
set -eu
library=/var/jb/Library/MobileSubstrate/DynamicLibraries/Snowboard.dylib
entry="$library SnowBoard"
if [ "$(id -u)" != 0 ]; then
  echo 'This fix needs root SSH access.' >&2
  exit 1
fi
if [ ! -f "$library" ]; then
  echo "SnowBoard library is missing: $library" >&2
  echo 'Install the rootless SnowBoard package first.' >&2
  exit 1
fi
current=$(sysctl -n kern.exec_inject)
case ";$current;" in
  *";$entry;"*)
    echo 'SnowBoard injection is already enabled. Close and reopen SnowBoard.'
    exit 0
    ;;
esac
if [ -n "$current" ]; then
  updated="$current;$entry"
else
  updated="$entry"
fi
if [ "${#updated}" -ge 512 ]; then
  echo 'Injection list is full; no settings were changed.' >&2
  exit 1
fi
sysctl -w "kern.exec_inject=$updated" >/dev/null
verified=$(sysctl -n kern.exec_inject)
case ";$verified;" in
  *";$entry;"*) echo 'Fix enabled. Close SnowBoard completely, then reopen Select Theme.' ;;
  *) echo 'The phone did not keep the new setting.' >&2; exit 1 ;;
esac
PHONE
