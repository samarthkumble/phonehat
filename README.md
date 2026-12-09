# PhoneHAT: your phone as a QNX sensor board

**No Raspberry Pi, no sensor HAT, no problem.** PhoneHAT turns the phone in your pocket into a sensor
device for QNX 8.0. A QNX resource manager publishes the phone's accelerometer as `/dev/phonehat/imu`,
decides events in real time at a fixed priority, and wakes any QNX program that is waiting on
`/dev/phonehat/events`.

The showcase is **air drums**: swing the phone like a drumstick, QNX detects the hit, the drum pad on QNX's
screen flashes and the phone plays the sound.

> Status: work in progress for the [QNX Global Hackathon](https://qnx.devpost.com/) (Low-level Software).
> Day 1 (9 Dec 2026): end-to-end loop working on QNX 8.0. See [evidence/](evidence/).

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
  end
  D -- "UDP: HIT seq g" --> B
  B -- "WSS" --> P
```

| Piece | What it does | QNX features |
|---|---|---|
| `qnx/phonehatd.c` | Receives samples, tracks gaps and staleness, decides hits, publishes three devices | `resmgr_attach`/`iofunc`, SCHED_FIFO receive thread (priority 22), timer delivering a pulse every 10 ms, priority-inheriting mutex, deferred `MsgReply` for blocking reads, unblock handling |
| `qnx/phonehat_pad.c` | Drum pad on QNX's display: flashes on each hit, live motion bar (red when stale), one tile per hit | Screen API (`libscreen`), blocking `read()` on `/dev/phonehat/events` |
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
   On QNX, as root:
   ```sh
   ~qnxuser/phonehatd &
   ~qnxuser/phonehat_pad &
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

From [evidence/](evidence/), day 1:

- The phone delivers **54–57 motion samples per second**, evenly spaced (16.7 ms, p95 17.0 ms).
- First QNX run: **1,553 samples, 0 missed, 31 hits decided on QNX**, 0.66 ms average from packet arrival to hit
  decision and reply.
- Over Wi-Fi, samples arrive in bursts (p95 gap about 110 ms). The driver flags this instead of hiding it:
  112 stale events in that run.

## Limits (honest)

- QNX runs as a VM on Windows, so timing numbers include the host's scheduling. Bare-metal numbers will differ.
- The phone page needs a secure context, so the bridge uses a self-signed certificate.
- Audio inside QNX did not work in this VM (QNX's USB controller drivers could not attach QEMU's emulated USB
  audio device), so the phone plays the sound.

## Built with AI assistance

Code and documentation were written with help from Claude (Anthropic). All measurements come from real runs on
the hardware described above.

## License

MIT, see [LICENSE](LICENSE).
