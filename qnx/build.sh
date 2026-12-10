#!/usr/bin/env bash
# Build PhoneHAT for QNX SDP 8.0, target x86_64 (QNX QEMU image), with qcc (gcc 12.2).
# Run on the Linux host (Ubuntu 24.04 / WSL2), not inside QNX.
set -e
cd "$(dirname "$0")"
source "${QNX_SDP:-$HOME/qnx800}/qnxsdp-env.sh" >/dev/null
CC="qcc -Vgcc_ntox86_64 -O2 -Wall"
$CC -o phonehatd phonehatd.c -lsocket -lm                       # resource manager
$CC -o phonehat_pad phonehat_pad.c -lscreen                     # Screen drum pad
$CC -o i2c-phonehat i2c_phonehat.c -li2c-master -lsecpol        # I2C bus driver (QNX I2C framework)
$CC -o mpu6050_demo mpu6050_demo.c                              # plain MPU-6050 client
$CC -o phonehat_hog phonehat_hog.c                              # CPU load generator
$CC -o phonehat_replay phonehat_replay.c -lsocket               # repeatable input + latency
ls -l phonehatd phonehat_pad i2c-phonehat mpu6050_demo phonehat_hog phonehat_replay
echo "Copy to the target:  scp phonehatd phonehat_pad i2c-phonehat mpu6050_demo phonehat_hog phonehat_replay qnxuser@<qnx-ip>:"
