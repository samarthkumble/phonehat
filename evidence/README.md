# Evidence

Every number in the main README comes from a file in this folder. Re-run the analysis with
`python3 evidence/analyze.py <csv>`.

## Day 1 (9 Dec 2026): can a phone feed QNX fast enough?

Phone: Android, Chrome, `devicemotion` events. Laptop: AMD Ryzen 5 5500U, Windows 11, WSL2 Ubuntu 24.04.
QNX: SDP 8.0 QEMU image under KVM. Link: phone's Wi-Fi hotspot, laptop as the only client.

| Run | File | Unique sensor ticks | Sensor rate | Arrival gap p95 / p99 | Gaps > 100 ms | Notes |
|---|---|---|---|---|---|---|
| 1 | `day1/wifi_run1_duplicate_listeners.csv` | 15,147 (+15,645 duplicates) | 56.6 /s | 102.7 / 192.4 ms | 798 in 267 s | Bug: each tap on *Start* added another listener. Fixed in `phone.html`. |
| 2 | `day1/wifi_run2.csv` | 3,574 (0 duplicates) | 54.4 /s | 115.8 / 186.7 ms | 203 in 66 s | After the fix. |
| 3 | `day1/qnx_stats_run3.txt` | 1,553 received by QNX, 0 missed | | | 65 | First run through `phonehatd` on QNX: 31 hits decided on QNX, 112 stale events flagged. |

What we learned:
- The phone's sensor clock is steady: 16.7 ms between ticks (p95 17.0 ms). The phone is not the problem.
- Delivery over Wi-Fi is bursty: samples arrive in clumps roughly every 100 ms (median gap 0.1 ms, p95 about 110 ms).
  This matches Wi-Fi power-save buffering on the laptop (beacon interval about 102 ms). Not yet proven; a
  power-save on/off comparison is planned.
- QNX's 10 ms watchdog was late by more than 1 ms on 29 of 13,940 ticks (worst 50.6 ms). QNX here runs as a
  guest VM on a non-real-time Windows host, so these numbers describe the VM, not QNX on bare metal.

## Day 2 (10 Dec 2026): does priority keep the drum on time under load?

Script: [`qnx/tests/rt_test.sh`](../qnx/tests/rt_test.sh), run on the QNX 8.0 target (QEMU/KVM, 8 vCPUs).
The same recorded session (`day1/wifi_run2.csv`, 3,574 samples, 66 s) is replayed into `phonehatd` over UDP
by `phonehat_replay` at priority 30, so every run gets identical input. A different variable changes in each run.
Raw output: [`day2/rt/`](day2/rt/).

| Run | CPU load | phonehatd receive priority | Samples processed | Hits | Hit processing avg / max | Sample → hit reply p50 / max |
|---|---|---|---|---|---|---|
| A | none | 22 | 3,574 / 3,574 | 69 | 31.6 / 62.1 µs | 0.84 / 2.79 ms |
| B | 8 threads busy-looping at priority 15 (every CPU) | 22 | 3,574 / 3,574 | 69 | 66.7 / 1,238.7 µs | 0.41 / 8.99 ms |
| C | same as B | **10** (an ordinary app) | **78 / 3,574** | **0** | n/a | n/a |
| A2 | none (repeat of A) | 22 | 3,574 / 3,574 | 69 | 31.2 / 126.8 µs | 0.76 / 2.32 ms |

What this shows:
- **The priority choice is what keeps the drum alive.** With every CPU saturated at priority 15, the driver at 22
  processed all 3,574 samples and found the same 69 hits as the unloaded runs. The same driver at priority 10
  processed 78 samples (the 1.3 s before the load started) and then nothing for 70 s: every hit was lost.
- Determinism: A, B and A2 found exactly the same 69 hits from the same input.
- Hit processing (packet received → decision → local listeners woken) stays in tens of microseconds; the worst
  case grew to 1.2 ms under load.
- Honest caveat: QNX here is a guest VM. When all 8 vCPUs spin, the Windows host has to share 12 hardware
  threads between them and everything else, so the VM itself gets preempted. That shows in the 10 ms watchdog
  (late by > 1 ms on 601 of 7,203 ticks in B vs 8 of 6,811 in A) and in B's 9 ms worst case. QNX cannot schedule
  around a host that has paused its virtual CPU; bare-metal numbers will be different and are not claimed here.
- B's median (0.41 ms) is lower than A's (0.84 ms). Our guess, not yet tested: idle virtual CPUs take longer to wake
  than busy ones.

### Emulated MPU-6050 over QNX's I2C framework

[`day2/i2c_mpu6050_demo.txt`](day2/i2c_mpu6050_demo.txt): `mpu6050_demo`, a plain MPU-6050 client using only
`<hw/i2c.h>` devctls, opened `/dev/i2c9` (served by `i2c-phonehat`), read `WHO_AM_I = 0x68`, woke the chip,
set ±4 g / ±500 °/s and streamed accelerometer values from the replayed phone session. Gyro read 0 because that
recording predates gyro forwarding.

### Live phone through the I2C chip

[`day2/live_phone_i2c_gyro.txt`](day2/live_phone_i2c_gyro.txt): the phone (Wi-Fi hotspot) streamed accelerometer
and gyroscope data; `mpu6050_demo` read 100 samples from `/dev/i2c9` while the phone was twisted and swung.
Gyro values reach the ±500 °/s full-scale range that the demo selected and clip there (`-500.3`), as a real
MPU-6050 does. In the same session `phonehatd` received 713 samples with 0 missed, decided 23 hits and woke
the Screen drum pad 23 times through `/dev/phonehat/events` (`events_delivered 23`).
