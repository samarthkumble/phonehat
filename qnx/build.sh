#!/usr/bin/env bash
# Build PhoneHAT for QNX SDP 8.0, target x86_64 (QNX QEMU image), with qcc (gcc 12.2).
# Run on the Linux host (Ubuntu 24.04 / WSL2), not inside QNX.
set -e
cd "$(dirname "$0")"
source "${QNX_SDP:-$HOME/qnx800}/qnxsdp-env.sh" >/dev/null
qcc -Vgcc_ntox86_64 -O2 -Wall -o phonehatd phonehatd.c -lsocket -lm
qcc -Vgcc_ntox86_64 -O2 -Wall -o phonehat_pad phonehat_pad.c -lscreen
ls -l phonehatd phonehat_pad
echo "Copy to the target:  scp phonehatd phonehat_pad qnxuser@<qnx-ip>:"
