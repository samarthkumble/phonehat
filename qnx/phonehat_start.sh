#!/bin/sh
# Start PhoneHAT on the QNX target. Run as qnxuser (uses sudo) from the directory holding the binaries.
#   phonehatd       /dev/phonehat/{imu,stats,events}, UDP 5005, receive thread at priority 22
#   i2c-phonehat    /dev/i2c9 with an emulated MPU-6050 at 0x68
#   phonehat_pad    drum pad on QNX Screen at priority 20 (keeps drawing under CPU load)
H=${H:-/data/home/qnxuser}
sudo slay -f phonehatd i2c-phonehat phonehat_pad 2>/dev/null; sleep 1
sudo sh -c "nohup $H/phonehatd > /tmp/phonehatd.log 2>&1 &"; sleep 1
sudo $H/i2c-phonehat --u 9 > /tmp/i2c.log 2>&1 < /dev/null   # it daemonizes; detach its output
sudo sh -c "nohup $H/phonehat_pad -P 20 > /tmp/pad.log 2>&1 &"; sleep 1
cat /tmp/phonehatd.log /tmp/pad.log; ls /dev/phonehat /dev/i2c9
