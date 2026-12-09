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
