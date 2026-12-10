# Codelab: turn your phone into a QNX sensor board

**Time:** about 90 minutes. **Hardware:** a laptop and the phone in your pocket. No Raspberry Pi, no sensor HAT.

You will run QNX 8.0 in a virtual machine, stream your phone's accelerometer and gyroscope into it, and read
that motion the way QNX programs read real hardware: through a resource manager (`/dev/phonehat/imu`) and
through an I2C bus with an MPU-6050 sensor on it (`/dev/i2c9`). Then you will measure why real-time
priorities matter, by saturating every CPU and watching what survives.

What you will learn:

1. How a QNX **resource manager** turns a C program into a file anyone can `cat`
2. How a **deferred reply** makes `read()` block until something happens
3. How a **timer pulse** drives a watchdog inside the same event loop
4. How **SCHED_FIFO priorities** decide who runs when the CPUs are full, and how to measure it
5. How QNX's **I2C framework** splits a bus driver into a resource manager (QNX's) and a hardware interface (yours)

---

## Step 0. Install QNX SDP 8.0 and the QEMU target (30 min, once)

1. Create a myQNX account and request the free QNX licence at **qnx.com/getqnx**. Wait until the licence
   shows in the QNX Software Center's licence manager. If it says *No Data to Display*, the request was not
   submitted yet.
2. On Windows, install **WSL2 with Ubuntu 24.04** (`wsl --install -d Ubuntu-24.04`). Linux users can skip this.
3. Install the **QNX Software Center** for Linux inside Ubuntu and, from it, **QNX SDP 8.0** and the
   **QNX 8.0 QEMU quick-start target** (it provides `mkqnximage`). Install QEMU and KVM support from Ubuntu
   (`sudo apt install qemu-system-x86 libvirt-daemon-system`).
4. Every new terminal needs the SDP environment:
   ```bash
   source ~/qnx800/qnxsdp-env.sh
   ```
5. Start the target and log in as `root` / `root`:
   ```bash
   cd ~/qnx800/images/qemu/qemu && mkqnximage --run
   ```
   > **AMD CPUs:** if the console says `Unable to access /dev/screen` and the log shows a `drm_virtio` mmap
   > failure, add `-cpu host,host-phys-bits-limit=40` to `local/snippets/qemu_options.custom` and
   > `output/build/qemu_options` (Intel: 39), then start again. The QNX launcher should appear.
6. Note the target's IP address: `ifconfig vtnet0` (ours was `192.168.122.146`).
7. To stop it: `kill $(cat ~/qnx800/images/qemu/qemu/output/qemu.pid)`.

## Step 1. Build PhoneHAT (5 min)

```bash
git clone https://github.com/samarthkumble/phonehat && cd phonehat
bash qnx/build.sh
```

`qcc -Vgcc_ntox86_64` cross-compiles six programs for x86_64 QNX 8.0. Copy them, and the helper scripts, to the
target (the stock image's `qnxuser` password is `qnxuser`):

```bash
cd qnx && scp phonehatd phonehat_pad i2c-phonehat mpu6050_demo phonehat_hog phonehat_replay \
    phonehat_start.sh tests/rt_test.sh ../evidence/day1/wifi_run2.csv qnxuser@192.168.122.146:
```

On the target (QNX console or `ssh qnxuser@...`):

```sh
~/phonehat_start.sh
```

You should see `/dev/phonehat` with `events imu stats`, and `/dev/i2c9`.

## Step 2. Connect your phone (10 min)

The phone page uses the motion sensors, which Chrome only allows on a secure (HTTPS) page, so the bridge
makes a self-signed certificate.

```bash
cd bridge && QNX_ADDR=192.168.122.146:5005 bash run.sh
```

It prints the laptop's addresses. Put the phone and the laptop on the same network. The phone's own hotspot
works best: many campus and office networks block devices from reaching each other. On the phone, type
`https://<laptop-address>:8443` in the **address bar** (not the search box), tap *Advanced → Proceed*, then
**Start sensors** once.

> **WSL2:** use mirrored networking (`[wsl2]` / `networkingMode=mirrored` in `%UserProfile%\.wslconfig`,
> then `wsl --shutdown`) and allow port 8443 through the Hyper-V firewall (admin PowerShell):
> `New-NetFirewallHyperVRule -Name PhoneHAT -DisplayName PhoneHAT -Direction Inbound -VMCreatorId '{40E0AC32-46A5-438A-A0B2-2B479E8F2E90}' -Protocol TCP -LocalPorts 8443`

Swing the phone like a drumstick. The pad on QNX's screen flashes and the phone plays the drum.

## Step 3. A resource manager is a file you wrote (10 min)

On the target:

```sh
cat /dev/phonehat/imu
cat /dev/phonehat/stats
```

Nothing on disk backs these files. `phonehatd` registered the names with the process manager:

```c
resmgr_attach(dpp, &rattr, "/dev/phonehat/imu", _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &imu_attr);
```

When `cat` calls `read()`, the kernel turns it into a message to `phonehatd`, which formats the latest
sample and replies:

```c
static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *vocb) {
    iofunc_ocb_t *ocb = (iofunc_ocb_t *)vocb;   /* RESMGR_OCB_T is void unless you define it */
    ...
    MsgReply(ctp->rcvid, (long)nbytes, buf + off, nbytes);
    return _RESMGR_NOREPLY;
}
```

The `stale` field and `age_ms` tell readers how old the data is. A driver should say when its data is old,
not hide it.

## Step 4. A read that waits for a drum hit (10 min)

```sh
cat /dev/phonehat/events      # blocks; swing the phone; Ctrl+C to stop
```

Each hit prints one line. This works because `io_read` for `/dev/phonehat/events` does **not** reply. It saves
the client's `rcvid` and returns `_RESMGR_NOREPLY`, so the client stays blocked in `read()`. When the receive
thread decides a hit, it replies to every waiting client:

```c
waiters[nwaiters].rcvid = ctp->rcvid;  ...  return _RESMGR_NOREPLY;    /* in io_read */
MsgReply(waiters[i].rcvid, (long)n, line, n);                          /* in the receive thread */
```

Ctrl+C works because `io_unblock` releases the waiting client with `MsgError(rcvid, EINTR)`. The drum pad
(`phonehat_pad.c`) uses exactly this: a thread blocks on `/dev/phonehat/events` and flashes the pad when it
wakes. No polling.

## Step 5. A watchdog driven by a pulse (5 min)

`phonehatd` asks the kernel for a timer that delivers a **pulse** (a tiny non-blocking message) to its own
channel every 10 ms:

```c
int code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, tick_handler, NULL);
int coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
SIGEV_PULSE_INIT(&ev, coid, 21, code, 0);
timer_create(CLOCK_MONOTONIC, &ev, &tid);
```

`tick_handler` runs in the same dispatch loop as `read()` requests. It marks data stale after 50 ms and
records how late each tick arrived (`watchdog_*` in `/dev/phonehat/stats`).

## Step 6. Priorities, measured (15 min)

The receive thread runs at `SCHED_FIFO` priority 22. To see what that buys, replay the same recorded swing
session four times while changing one thing at a time:

```sh
~/rt_test.sh            # about 5 minutes; results in /tmp/rt/
cat /tmp/rt/*.replay /tmp/rt/*.stats
```

- **A:** no load, driver at 22
- **B:** `phonehat_hog` busy-loops at priority 15 on every CPU, driver at 22
- **C:** same load, driver at **10** (where ordinary programs run)
- **A2:** repeat of A

Our results (QNX in a VM on a laptop, see `evidence/`):

| Run | Samples processed | Hits |
|---|---|---|
| A | 3,574 / 3,574 | 69 |
| B | 3,574 / 3,574 | 69 |
| C | 78 / 3,574 | 0 |
| A2 | 3,574 / 3,574 | 69 |

QNX's scheduler always runs the highest-priority ready thread. A priority-15 hog can't delay a priority-22
thread, but it completely starves a priority-10 one. Try it live while you drum:

```sh
sudo ~/phonehat_hog -p 12 -t 20
```

Your shell freezes, and so does the drum pad on screen: QNX's display server (`screen`) does its compositing
in threads at ordinary priority (`pidin -F "%a %N %p" | grep screen` shows 10, 15 and 20), and the pad can only
draw through it. **But keep listening to the phone: it keeps drumming.** Hit decisions run in `phonehatd` at
22, and the network stack (`io-sock`) at 21, so the decision travels back to the phone while everything else
waits. When the hog ends, the pad catches up and its tiles show every hit that happened during the freeze.

That is the real lesson of priorities: a system is only as real-time as the slowest thing in the path you
care about. Put the whole path (input, decision, output) above the load, and measure it.

> In a VM the host can still pause QNX's virtual CPUs, which is why the worst case under load grows. QNX
> controls scheduling inside the VM, not the host underneath it.

## Step 7. An I2C bus driver on QNX's framework (15 min)

QNX's I2C framework splits a bus driver in two:

- **`libi2c-master`** (QNX's) provides `main()`, the resource manager, `/dev/i2cN`, security-policy support and
  every `DCMD_I2C_*` devctl.
- **The hardware interface** (yours) fills a function table: `init`, `send`, `recv`, `xfer`, `set_slave_addr`,
  `set_bus_speed`, `driver_info` and so on.

```c
int i2c_master_getfuncs(i2c_master_funcs_t *funcs, int tabsize) {
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, send, phat_send, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, recv, phat_recv, tabsize);
    ...
}
```

Build it with `qcc ... i2c_phonehat.c -li2c-master -lsecpol`. A real driver writes controller registers. Ours
answers as an **MPU-6050** at address 0x68:
- it powers up asleep (`PWR_MGMT_1 = 0x40`),
- `WHO_AM_I` (0x75) reads `0x68`,
- `ACCEL_CONFIG`/`GYRO_CONFIG` select the range,
- and reads from 0x3B return big-endian accelerometer, temperature and gyroscope values.

The data comes from `phonehatd` through POSIX shared memory guarded by a seqlock (`phonehat_shm.h`), so the
I2C driver never blocks the receive thread.

Now run a program that knows nothing about phones:

```sh
sudo ~/mpu6050_demo /dev/i2c9 50
```

It reads `WHO_AM_I`, wakes the chip, sets ±4 g and ±500 °/s, and prints your phone's motion. Twist the phone
hard: the gyro clips at ±500 °/s, just like the real chip at that range.

**Exercise:** emulate `SMPLRT_DIV` properly, so `DATA_RDY` (bit 0 of `INT_STATUS`) only sets at the
configured sample rate. Or add a second device at another address on the same bus.

## Step 8. Make it yours

- Replace the drum with your own event: a fall detector, a tilt alarm, a gesture-controlled robot in simulation.
- Record a session (the bridge logs every sample) and use `phonehat_replay` as a regression test for your
  detection code: same input, same answer, every time.
- Read the sensor through `/dev/i2c9` in code you will later run on real hardware with a real MPU-6050.

## Troubleshooting

| Symptom | Fix |
|---|---|
| `mkqnximage: command not found` | `source ~/qnx800/qnxsdp-env.sh` in that terminal |
| Licence manager shows *No Data to Display* | Submit the licence request at qnx.com/getqnx and wait for the confirmation |
| QNX console: `Unable to access /dev/screen` (AMD) | `host-phys-bits-limit=40` in the QEMU options (Step 0) |
| Phone: *This site can't be reached* | Same network? Try the phone's hotspot; check the WSL firewall rule; use the address bar |
| Phone shows samples twice as fast as expected | Tap *Start sensors* only once (fixed in the current page) |
| `address already in use` for port 8443 | `pkill -f bridge.py` |
| `/dev/i2c9: Permission denied` | The framework creates it root-only: use `sudo` or a security policy |
| Ctrl+A X does nothing (Windows Terminal) | `kill $(cat ~/qnx800/images/qemu/qemu/output/qemu.pid)` |
