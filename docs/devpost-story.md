## Inspiration

I wanted to learn QNX the way it is used in the real world: drivers, sensors, real-time decisions. Every
tutorial starts the same way: *take your Raspberry Pi and wire up a sensor*. I don't have a Raspberry Pi, and
I can't buy one right now. But I do carry a phone with an accelerometer and a gyroscope, sampled 60 times a
second. So I asked: **can the phone be the sensor board, and can QNX treat it like real hardware?**

## What it does

PhoneHAT streams your phone's motion into QNX 8.0 and presents it the way QNX presents real hardware:

- **`/dev/phonehat/imu`, `/stats`, `/events`**: a QNX **resource manager**. `cat` the latest sample (with its
  age and a stale flag), read delivery statistics, or block on `/events` until the next drum hit.
- **`/dev/i2c9` with an MPU-6050 on it**: an **I2C bus driver built on QNX's own I2C framework**
  (`libi2c-master`). It emulates InvenSense's MPU-6050 at address 0x68: WHO_AM_I, sleep and wake, range
  registers, big-endian data registers. An ordinary MPU-6050 program reads your phone through standard
  `DCMD_I2C_*` devctls without knowing it isn't a real chip.
- **Air drums**: swing the phone like a drumstick. QNX decides the hit at real-time priority, a drum pad
  flashes on QNX's own display (Screen API), and the phone plays the sound.

## How we built it

- **phonehatd** (C, QNX resource manager):
  - a `SCHED_FIFO` receive thread at priority 22,
  - a 10 ms kernel timer delivering a **pulse** to its own channel, which acts as a staleness watchdog,
  - a priority-inheriting mutex,
  - **deferred replies**, so `read()` on `/dev/phonehat/events` blocks until a hit; unblock handling makes
    Ctrl+C work,
  - publishes each sample to POSIX shared memory, guarded by a seqlock.
- **i2c-phonehat** (C): the hardware-interface half of QNX's I2C framework (`i2c_master_getfuncs`, `send`,
  `recv`, `xfer`...). QNX's library provides the resource manager, `/dev/i2cN` and security-policy support.
  We provide an MPU-6050 at register level.
- **phonehat_pad** (C, QNX Screen): a drum pad that wakes only on `/dev/phonehat/events`, with no polling for
  hits.
- **Bridge** (Python): the phone needs HTTPS for motion sensors, so a small host bridge serves the page and
  receives motion over a secure WebSocket. It forwards to QNX over UDP and relays QNX's decisions back.
- **Test tools:**
  - `phonehat_replay` replays a recorded session with the original timing and measures per-hit latency,
  - `phonehat_hog` saturates every CPU at a chosen priority,
  - `rt_test.sh` runs the experiment.

## Evaluation: does priority keep the drum on time?

The same recorded 66-second swing session (3,574 samples) was replayed four times on the QNX 8.0 target,
changing one thing at a time:

| CPU load | Driver priority | Samples processed | Hits |
|---|---|---|---|
| none | 22 | 3,574 / 3,574 | 69 |
| every CPU busy at priority 15 | 22 | 3,574 / 3,574 | 69 |
| every CPU busy at priority 15 | 10 (ordinary app) | 78 / 3,574 | 0 |
| none (repeat) | 22 | 3,574 / 3,574 | 69 |

With every CPU saturated, the driver at priority 22 found all 69 hits; hit processing stayed at tens of
microseconds (66.7 µs average, 1.2 ms worst). The same driver at an ordinary priority lost the entire session.
Same input, same 69 hits in every run where it was allowed to run.

Live with the phone: 713 samples, 0 missed, 23 hits, the drum pad woken 23 of 23 times. Gyro read through
`/dev/i2c9` clipped at exactly ±500 °/s, the range the client selected.

**Honest limits:** QNX runs as a VM on a Windows laptop, so when every virtual CPU is busy the host sometimes
pauses QNX itself. That is why the worst case under load is 9 ms and why the 10 ms watchdog shows late ticks.
We report these numbers rather than hide them; bare-metal results will differ. All raw logs are in
[`evidence/`](https://github.com/samarthkumble/phonehat/tree/main/evidence).

## Challenges we ran into

- **QNX graphics failed on our AMD laptop:** a `drm_virtio` mmap of 962 GB failed. QNX's troubleshooting docs
  led to `-cpu host,host-phys-bits-limit=40`.
- **Wi-Fi delivers samples in bursts.** The phone samples at a steady 16.7 ms, but samples arrive in clumps
  about every 100 ms. Instead of hiding it, the driver timestamps every sample, flags stale data and counts gaps.
- **Every sample arrived 2–3 times.** Each tap on *Start* added another sensor listener. We found it from the
  logs, not by eye.
- **We tried to make QNX play the drum through emulated USB audio.** Neither emulated USB controller worked
  with this QNX image, so we time-boxed it and moved the sound to the phone.

## Accomplishments that we're proud of

- A real QNX I2C bus driver on QNX's own framework, read by ordinary MPU-6050 code.
- A measured, repeatable demonstration of why real-time priorities matter, with raw data anyone can re-run.
- Zero hardware purchased.

## What we learned

How QNX's message-passing design shapes drivers: files are servers, `read()` is a message, and "blocking
until something happens" is just a reply you haven't sent yet. And that priorities only mean something
once you measure them under load.

## What's next

- Run phonehatd under QNX's SLM with a security policy instead of root.
- More emulated sensors on the same bus (magnetometer, barometer) from the phone's other sensors.
- Use recorded sessions as regression tests for sensor-processing code before real hardware exists.

## Demo video

https://youtu.be/959_YIyZLd4

## Try it

Follow the [codelab](https://github.com/samarthkumble/phonehat/blob/main/docs/CODELAB.md). Tested on QNX SDP 8.0,
x86_64 QEMU target (`mkqnximage`), qcc / gcc 12.2, Ubuntu 24.04 on WSL2.

*Built with AI assistance (Claude); every number comes from a real run, with raw logs in the repo.*
