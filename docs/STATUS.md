# PhoneHAT: working notes

The project's memory: where things stand, how to restart, what was decided and why. Updated at the end of each
work session.

## Status (10 Dec 2026, afternoon): submission prep

- Codelab (`docs/CODELAB.md`), start script, Devpost text, gallery images and a full video draft done.
  The draft has placeholders for two real clips Samarth records tonight: A (friend films the drumming, about 30 s)
  and B (screen + mic: hog at priority 12 while drumming, about 60 s). Saved as `clipA.mp4` and `clipB.mp4` in Downloads\phonehat.
- Video project backup: `Downloads\phonehat\submission\video-project.tgz` (scripts, voice-over, scenes).
  Voice: Kokoro TTS (am_michael), model files from github.com/thewh1teagle/kokoro-onnx releases.
  Finish: `python3 clips.py A clipA.mp4 START END`, `python3 clips.py B clipB.mp4 START END HOG_AT`, then
  `python3 assemble.py clips`.
- Verified by screenshots: under a priority-12 hog, QNX Screen freezes (it composites at ordinary priority)
  and catches up afterwards; hit decisions and UDP replies continue. The codelab says so.
- Screen can wedge if a Screen client is killed while blocked on it (seen once): restart QNX.
- QNX can be restarted by the helper: kill the qemu pid, then `setsid script -qfc "...mkqnximage --run" /tmp/qnx_console.log`.

## Status (10 Dec 2026, day 2)

- **i2c-phonehat** built on QNX's I2C framework (`libi2c-master` + `-lsecpol`), `--u 9` → `/dev/i2c9`; plain
  `mpu6050_demo` reads WHO_AM_I 0x68 and live accel. Gyro now forwarded by the bridge (8-field UDP).
- **Real-time test done** (evidence/README.md, day 2): priority 22 under full CPU load keeps all 3,574 samples and
  69/69 hits; priority 10 loses everything.
- Helper runner + SSH: Claude runs builds and QNX commands via `runner.sh` jobs; QNX login is `qnxuser` with key,
  `sudo` works without password. Root key login is refused by sshd.

## Status (9 Dec 2026, end of day 1)

- End-to-end loop working: phone (Chrome, Wi-Fi hotspot) → `bridge/bridge.py` (WSL2 Ubuntu) → UDP →
  `phonehatd` on QNX → `/dev/phonehat/events` → `phonehat_pad` flashes on QNX Screen; QNX's hit decision is also
  sent back to the phone, which plays the drum sound.
- Repo created and first commit pushed (MIT).
- Category: **Low-level Software**. Deadline **Wed 16 Dec 2026, 12:30 AM IST** (15 Dec 2:00 PM ET). Target: submit Mon 14 Dec.

## Environment

| Thing | Value |
|---|---|
| Host | Windows 11 laptop, AMD Ryzen 5 5500U, WSL2 Ubuntu 24.04 (user `samarth`), mirrored networking |
| SDP | QNX SDP 8.0 at `~/qnx800`, `source ~/qnx800/qnxsdp-env.sh`, `qcc -Vgcc_ntox86_64` (gcc 12.2) |
| Target | QNX 8.0 QEMU image in `~/qnx800/images/qemu/qemu`, `mkqnximage --run`, KVM, login root/root |
| QNX IP | 192.168.122.146 (libvirt bridge `virbr0`, host side 192.168.122.1) |
| Laptop IP on phone hotspot | 10.157.134.148 on 9 Dec (changes; `run.sh` prints the current one) |
| Programs on target | `~qnxuser/phonehatd`, `~qnxuser/phonehat_pad` (persist across reboots; `/tmp` does not) |
| Copy to target | `scp <files> qnxuser@192.168.122.146:` (password `qnxuser`) |
| Firewall | Hyper-V firewall rule "PhoneHAT" allows TCP 8443 into WSL |

## Restart checklist

1. Ubuntu window A: `source ~/qnx800/qnxsdp-env.sh` (new windows need it), then `cd ~/qnx800/images/qemu/qemu && mkqnximage --run`, log in root/root, then
   `~qnxuser/phonehatd &` and `~qnxuser/phonehat_pad &`
2. Ubuntu window B: `cd ~/phonehat/spike && QNX_ADDR=192.168.122.146:5005 bash run.sh`
3. Phone: laptop on the phone's hotspot; open `https://<laptop-ip>:8443` in the **address bar**, Advanced → Proceed,
   tap Start sensors **once**.
4. Stop QNX: `kill $(cat ~/qnx800/images/qemu/qemu/output/qemu.pid)` (Ctrl+A X did not work in Windows Terminal).

## Fixes and gotchas found

- **AMD + QEMU graphics:** Screen failed (`drm_virtio` mmap of 962 GB). Fix: `-cpu host,host-phys-bits-limit=40`
  in `local/snippets/qemu_options.custom` and `output/build/qemu_options` (Intel: 39).
- **Licence "No Data to Display":** the free licence request had not been submitted; submitting at qnx.com/getqnx fixed it.
- **Phone page:** each tap on Start added another listener (2-3x duplicate samples). Fixed with a start guard.
- **Typing the IP into Google's search box** searches instead of browsing: use the address bar.
- **Old bridge holding port 8443:** `pkill -f bridge.py`.
- **Resource manager read handler:** `RESMGR_OCB_T` is `void` by default; cast to `iofunc_ocb_t *`.
- **Audio in QNX: abandoned.** QNX 8 image ships `io-snd` with only `sndrv-ctrl-usb.so`. QEMU `qemu-xhci` +
  `usb-audio` → QNX xhci "Enable Slot Command Failed"; `-usb` (UHCI) → no USB bus seen. Reverted to `.bak2`.
  The phone plays the sound; QNX shows the hit on Screen.
- **Sensor Framework external driver:** SDP 8.0 install has no `external_sensor_api.h`, so we use a resource manager.
  `hw/i2c.h` is present, which is what the virtual I2C plan relies on.
- **USB tethering** works on Windows (adapter "Ethernet", e.g. 10.63.147.111) but WSL mirrored mode only sees new
  adapters after `wsl --shutdown`. Not pursued; Wi-Fi is the demo link for now.

## Measurements so far (see evidence/)

- Phone sensor: 54-57 samples/s, 16.7 ms apart (p95 17.0 ms).
- Wi-Fi delivery bursty: arrival gap p95 about 110 ms, p99 about 190 ms. Hypothesis: laptop Wi-Fi power save (beacon about 102 ms).
  Long stretches were clean (RTT 7-9 ms), with bad patches every 30-50 s.
- QNX run 3: 1,553 samples, 0 missed, 31 hits, 0.66 ms average from packet to hit decision + reply, 112 stale events;
  10 ms watchdog late > 1 ms on 29 of 13,940 ticks (worst 50.6 ms) because QNX is a VM on Windows.

## Plan

| Day | Work |
|---|---|
| Thu 10 Dec | DONE: i2c-phonehat (QNX I2C framework) + mpu6050_demo; real-time test A/B/C/A2. Next: live phone gyro check, pad under load for the video |
| Fri 11 Dec | Start `phonehatd` under SLM, add a security policy; Wi-Fi power-save on/off comparison (one change at a time) |
| Sat 12 Dec | Pre-registered evaluation run → results table |
| Sun 13 Dec | Codelab (tutorial bonus), README, demo video < 3 min |
| Mon 14 Dec | Devpost write-up; Samarth submits |
| Tue 15 Dec | Buffer |

## Why this project (from the research)

- Least crowded: no phone-as-sensor or music entries among about 180 hackathon repos (9 Dec); crowded clusters are trace
  analysers, porting agents, medical controllers, automotive gateways.
- Past QNX winners skew to hardware with a physical demo (Beats By Air air drums at Hack the 6ix used I2C
  sensors); PhoneHAT gives a physical demo with no hardware purchase.
- Lessons from Amazon 2026: a named person with a real pain (here: the builder, who cannot buy a Raspberry Pi), go deep on
  the sponsor's own technology, honest measured evidence, start early.
