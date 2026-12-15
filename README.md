# PhoneHAT: your phone as a QNX sensor board

**No Raspberry Pi, no sensor HAT, no problem.** PhoneHAT turns the phone in your pocket into a sensor
board for QNX 8.0. A QNX resource manager publishes the phone's motion as `/dev/phonehat/imu`, decides events
in real time at a fixed priority and wakes any program waiting on `/dev/phonehat/events`. A QNX I2C bus
driver, built on QNX's own I2C framework, presents the phone as an **MPU-6050 accelerometer/gyroscope on
`/dev/i2c9`**, so ordinary MPU-6050 code runs against your phone.

The showcase is **air drums**: swing the phone like a drumstick, QNX detects the hit, the drum pad on QNX's
screen flashes and the phone plays the sound.

> Built for the [QNX Global Hackathon](https://qnx.devpost.com/) (Low-level Software).
> **Demo video (2:41): https://youtu.be/959_YIyZLd4**
>
> **New to QNX? Start with the [codelab](docs/CODELAB.md)**: about 90 minutes from nothing to your phone on `/dev/i2c9`.

## How it works

```mermaid
flowchart LR
  P["Phone (Chrome)<br/>devicemotion, 60 Hz"] -- "WSS (TLS)" --> B["bridge.py<br/>Linux host"]
  B -- "UDP: seq,t,ax,ay,az" --> D
  subgraph QNX["QNX 8.0"]
    D["phonehatd<br/>resource manager"]
    D -->|"/dev/phonehat/imu"| A["any QNX program"]
    D -->|"/dev/phonehat/events<br/>(blocking read)"| PAD["phonehat_pad<br/>Screen app"]
    T["10 ms timer pulse<br/>staleness watchdog"] --> D
    D -->|"shared memory<br/>(seqlock)"| I["i2c-phonehat<br/>QNX I2C framework"]
    I -->|"/dev/i2c9<br/>DCMD_I2C_*"| M["mpu6050_demo<br/>(any MPU-6050 code)"]
  end
  D -- "UDP: HIT seq g" --> B
  B -- "WSS" --> P
```

| Piece | What it does | QNX features |
|---|---|---|
| `qnx/phonehatd.c` | Receives samples, tracks gaps and staleness, decides hits, publishes three devices | `resmgr_attach`/`iofunc`, SCHED_FIFO receive thread (priority 22), timer delivering a pulse every 10 ms, priority-inheriting mutex, deferred `MsgReply` for blocking reads, unblock handling |
| `qnx/i2c_phonehat.c` | I2C bus driver: emulated MPU-6050 at 0x68 (WHO_AM_I, sleep/wake, ±2–16 g and ±250–2000 °/s ranges, data-ready flag) fed from shared memory | QNX I2C framework hardware interface (`i2c_master_getfuncs`, `libi2c-master`, security-policy-aware resmgr), POSIX shared memory |
| `qnx/mpu6050_demo.c` | An ordinary MPU-6050 reader; knows nothing about phones | `<hw/i2c.h>` `DCMD_I2C_SENDRECV`/`DCMD_I2C_SEND` |
| `qnx/phonehat_replay.c`, `qnx/phonehat_hog.c`, `qnx/tests/rt_test.sh` | Repeatable input from a recorded session with per-hit latency; CPU load at a chosen priority; the real-time test | `clock_nanosleep(TIMER_ABSTIME)`, SCHED_FIFO |
| `qnx/phonehat_pad.c` | Drum pad on QNX's display (`-P 20`: real-time priority for its own threads): flashes on each hit, live motion bar (red when stale), one tile per hit | Screen API (`libscreen`), blocking `read()` on `/dev/phonehat/events` |
| `bridge/bridge.py` | Serves the phone page over HTTPS, receives motion over a secure WebSocket, forwards to QNX over UDP, relays QNX's hits back | runs on the host (Linux) |
| `bridge/phone.html` | Streams accelerometer data, plays the drum sound and flashes on QNX's command | browser |

### The devices

```
$ cat /dev/phonehat/imu
seq 1552 t_phone_ms 28834.8 age_ms 72.7 ax 1.600 ay 1.700 az 2.700 g 0.36 stale 1

$ cat /dev/phonehat/events        # blocks; prints one line per hit
hit 1 seq 2087 g 3.12

$ cat /dev/phonehat/stats
samples 1553
missed 0
...
```

### The I2C bus

```
$ sudo ./mpu6050_demo /dev/i2c9
/dev/i2c9: speed modes 0x3, address modes 0x2
WHO_AM_I = 0x68 (MPU-6050)
accel g  x  -0.33 y  -0.56 z  +2.35 | gyro deg/s x ... | temp 25.0 C
```

## Build and run

Tested with **QNX SDP 8.0** (QNX Software Center, Linux host), target **x86_64**: the QNX 8.0 QEMU image
(`mkqnximage`) under KVM, on Ubuntu 24.04 in WSL2. Toolchain: **qcc** (`-Vgcc_ntox86_64`, gcc 12.2).

1. **Build** (Linux host, SDP installed in `~/qnx800`):
   ```bash
   bash qnx/build.sh
   ```
2. **Copy to the target and start** (password for `qnxuser` is `qnxuser` on the stock image):
   ```bash
   scp qnx/phonehatd qnx/phonehat_pad qnxuser@<qnx-ip>:
   ```
   On QNX, as root (or with `sudo` as `qnxuser`):
   ```sh
   ~qnxuser/phonehat_start.sh         # phonehatd, i2c-phonehat (/dev/i2c9), drum pad at priority 20
   sudo ~qnxuser/mpu6050_demo /dev/i2c9
   sudo ~qnxuser/phonehat_hog -p 12 -t 20   # saturate every CPU: the shell and screen freeze, the drum decisions keep flowing
   ```
3. **Start the bridge** on the host (needs `python3-websockets` and `openssl`; `run.sh` installs them):
   ```bash
   cd bridge && QNX_ADDR=<qnx-ip>:5005 bash run.sh
   ```
4. **Phone**: same network as the host. Open `https://<host-ip>:8443`, accept the self-signed
   certificate warning, tap **Start sensors**, swing.

AMD hosts: if QNX's Screen fails with a `drm_virtio` mmap error, add `-cpu host,host-phys-bits-limit=40`
to `local/snippets/qemu_options.custom` (use 39 on Intel).

## Results so far

**Real-time under load** ([evidence/](evidence/), day 2). The same 66 s recorded session is replayed four times:

| CPU load | Driver priority | Samples processed | Hits | Sample → hit reply (p50 / max) |
|---|---|---|---|---|
| none | 22 | 3,574 / 3,574 | 69 | 0.84 / 2.8 ms |
| every CPU busy at priority 15 | 22 | 3,574 / 3,574 | 69 | 0.41 / 9.0 ms |
| every CPU busy at priority 15 | 10 | 78 / 3,574 | 0 | n/a |
| none (repeat) | 22 | 3,574 / 3,574 | 69 | 0.76 / 2.3 ms |

Same driver, same input: at priority 22 it does not miss a hit while every CPU is saturated; at an ordinary
priority it loses the whole session. (QNX runs as a VM here; see limits.)

Day 1:

- The phone delivers **54–57 motion samples per second**, evenly spaced (16.7 ms, p95 17.0 ms).
- First QNX run: **1,553 samples, 0 missed, 31 hits decided on QNX**, 0.66 ms average from packet arrival to hit
  decision and reply.
- Over Wi-Fi, samples arrive in bursts (p95 gap about 110 ms). The driver flags this instead of hiding it:
  112 stale events in that run.

## Limits (honest)

- QNX runs as a VM on Windows, so timing numbers include the host's scheduling. Bare-metal numbers will differ.
- The MPU-6050 is emulated at register level for the parts a typical driver uses (identity, power, ranges, data
  registers, data-ready). FIFO, interrupts, DMP and self-test are not emulated. Temperature is fixed at 25 °C.
- `/dev/i2c9` is created root-only by the framework; clients run as root or through a security policy.
- The phone page needs a secure context, so the bridge uses a self-signed certificate.
- Audio inside QNX did not work in this VM (QNX's USB controller drivers could not attach QEMU's emulated USB
  audio device), so the phone plays the sound.

## Built with AI assistance

Code and documentation were written with help from Claude (Anthropic). All measurements come from real runs on
the hardware described above.

## License

MIT, see [LICENSE](LICENSE).
