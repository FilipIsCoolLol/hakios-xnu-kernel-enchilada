#!/bin/sh
# Build and run on the host. Never run on the phone or with root.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -pedantic \
    tools/test-enchilada-smb2.c -o "$work/test-enchilada-smb2"
"$work/test-enchilada-smb2"
