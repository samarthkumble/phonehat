#!/bin/sh
# Real-time test, run on the QNX target as qnxuser (uses sudo).
# The same recorded phone session (wifi_run2.csv) is replayed three times:
#   A  no load,                        phonehatd receive thread at priority 22
#   B  CPU hog at priority 15 on every CPU, phonehatd at 22
#   C  same hog,                       phonehatd at priority 10 (an ordinary app)
#   A2 no load again (checks that A is repeatable)
# The replayer runs at priority 30 so the input timing is identical in every run.
R=/tmp/rt; rm -rf $R; mkdir -p $R
H=/data/home/qnxuser
sudo slay -f phonehat_replay phonehat_hog 2>/dev/null; sleep 1   # no leftovers from earlier runs
{ uname -a; sudo pidin -F "%a %N %p" | grep -E "io-sock|phonehat" ; } > $R/env.txt 2>&1
run() {
  name=$1; rxprio=$2; hog=$3
  sudo slay -f phonehatd 2>/dev/null; sleep 1
  sudo sh -c "nohup $H/phonehatd -P $rxprio > /tmp/phonehatd.log 2>&1 &"; sleep 1
  sudo $H/phonehat_replay -P 30 $H/wifi_run2.csv > $R/$name.replay 2>&1 &
  sleep 1
  if [ "$hog" = 1 ]; then sudo $H/phonehat_hog -p 15 -t 70 > $R/$name.hog 2>&1 & fi
  wait
  cat /dev/phonehat/stats > $R/$name.stats
}
run A_noload_prio22 22 0
run B_hog15_prio22 22 1
run C_hog15_prio10 10 1
run A2_noload_prio22 22 0
sudo slay -f phonehatd 2>/dev/null; sleep 1
sudo sh -c "nohup $H/phonehatd > /tmp/phonehatd.log 2>&1 &"
touch $R/DONE
