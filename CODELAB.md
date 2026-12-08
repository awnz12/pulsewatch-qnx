# Codelab: Your First Real-Time Program on QNX 8.0

**What you'll build:** PulseWatch — a small simulated patient monitor that
runs on QNX 8.0 in QEMU, built from QNX-native message passing, timer
pulses, fixed-priority threads, and timestamp-counter latency measurements.

**Time:** ~1 hour once the SDP is installed (the install itself is a large
download — start it first and read ahead while it runs).

**You need:** a Linux machine (a VM is fine), ~10 GB free disk, and a free
QNX Everywhere account. No embedded hardware, no embedded experience.

---

## Step 0 — Get the free license and the SDP

1. Create a free account at [qnx.com](https://www.qnx.com) (myQNX).
2. Complete the **QNX Everywhere** license form at
   [qnx.com/getqnx](https://www.qnx.com/getqnx). In the myQNX License
   Manager, **accept the license and deploy it** to your account — nothing
   below works until this is done.
3. Download and install **QNX Software Center** (Linux build) from your
   myQNX account, sign in with it, and install the
   **QNX Software Development Platform 8.0**. This is several GB; on a slow
   connection it is the longest step of the whole codelab.
4. Also install QEMU on the host: `sudo apt-get install qemu-system-x86`.

When it finishes, load the SDP environment — every later command assumes
this has been done in the current shell:

```sh
source <your-sdp-path>/qnxsdp-env.sh
qcc -V        # should list gcc_ntox86_64 (GCC 12.2.0)
```

## Step 1 — Build a bootable QNX image and boot it

The SDP ships **no prebuilt QEMU disk image**; you build one with
`mkqnximage`, which assembles the boot loader, kernel image (IFS) and the
system/data partitions:

```sh
mkdir ~/qnx-vm && cd ~/qnx-vm
mkqnximage --clean --noprompt
ls output/    # disk-qemu.vmdk + ifs.bin are the pieces QEMU needs
```

Boot it headless, with the serial console on a Unix socket so you can drive
it from a terminal (or a script):

```sh
qemu-system-x86_64 -smp 2 -cpu max -m 1G \
  -drive file=output/disk-qemu.vmdk,if=ide,id=drv0 \
  -kernel output/ifs.bin \
  -object rng-random,filename=/dev/urandom,id=rng0 \
  -device virtio-rng-pci,rng=rng0 \
  -display none \
  -serial unix:/tmp/qnx-serial.sock,server,nowait \
  -monitor unix:/tmp/qnx-mon.sock,server,nowait
```

Connect to the console (e.g. `socat - UNIX-CONNECT:/tmp/qnx-serial.sock`)
and wait for `Startup complete`. Press Enter and you get a root shell.
Prove to yourself where you are:

```sh
uname -a     # QNX noname 8.0.0 ... x86pc x86_64
pidin        # procnto (the microkernel) + the core services, all running
```

**Checkpoint:** you are looking at a real QNX 8.0 system. Everything after
this is just programming.

## Step 2 — The four QNX ideas PulseWatch is built from

PulseWatch is one C file, but it is deliberately built *the QNX way*:

1. **Message passing is the IPC.** A server thread calls `ChannelCreate()`.
   Client threads `ConnectAttach()` to that channel and `MsgSend()` a
   struct; the server `MsgReceive()`s it, does its work, and `MsgReply()`s.
   The send blocks until the reply — that synchrony is what makes the
   round-trip time below meaningful.
2. **Pulses are the other half.** A pulse is a tiny non-blocking
   notification delivered into the same channel. PulseWatch arms a kernel
   timer with `SIGEV_PULSE_INIT` + `timer_create()` so a pulse arrives
   every second; `MsgReceive()` returns `0` for a pulse (vs. a real
   `rcvid` for a message), and that pulse — not a `sleep()` — drives the
   once-per-second display.
3. **Priorities are real.** Threads run `SCHED_FIFO` at fixed priorities:
   monitor 15, heart-rate sensor 14, SpO2 11, temperature 9. When two
   threads want the CPU, the numbers decide — deterministically.
4. **Time is measured in cycles.** `ClockCycles()` reads the CPU timestamp
   counter. Divide by `SYSPAGE_ENTRY(qtime)->cycles_per_sec` and you have
   honest microseconds for every `MsgSend` round trip.

## Step 3 — Build PulseWatch

Grab this repository, then:

```sh
source <your-sdp-path>/qnxsdp-env.sh
make
file pulsewatch
# ELF 64-bit LSB pie executable, x86-64, ... interpreter /usr/lib/ldqnx-64.so.2
```

That one `qcc -Vgcc_ntox86_64` line in the Makefile is the entire build
system. Read `src/pulsewatch.c` now — find the four ideas from Step 2 in
the code before you run it.

## Step 4 — Ship it inside the image

Programs get into the guest by becoming part of the image. Append the line
from `image/system_files.custom.snippet` to your image project's
`local/snippets/system_files.custom` (it places the binary at
`/system/bin/pulsewatch`, on the guest PATH), rebuild, and reboot:

```sh
cd ~/qnx-vm
mkqnximage --clean --noprompt
# ... boot QEMU with the Step 1 command ...
```

## Step 5 — Run it, and read the numbers

```sh
pulsewatch 20
```

One status line per second: vitals, cumulative message count, and the HR
sensor's IPC round-trip average/max so far. At t≈11 s the simulated patient
goes tachycardic — watch the trace climb, the `*** ALARM ***` fire for a few
seconds, then recovery. The run ends with a summary (full capture:
`docs/sample-run.txt`):

```
IPC round-trip (HR sensor): min 93.9 us  avg 213.2 us  max 472.1 us over 69 MsgSend calls
Alarm ticks:       4
```

**How to read the latency:** that is the full cost of "sensor thread wakes
→ message copied to the monitor → monitor runs → reply copied back", as
scheduled by a real microkernel. The sample above is from QEMU *without*
KVM on a small shared host, so the numbers are inflated and jittery —
which is itself the lesson: PulseWatch measures the target it runs on.
Run it on bare metal or a Raspberry Pi and the same code tells a very
different (much faster) story.

## Step 6 — Make it yours (exercises)

1. Add a fourth sensor (blood pressure, 0.2 Hz, priority 7). Which files
   change? (One struct field, one config row, one print column.)
2. Lower the monitor's priority below the HR sensor's and re-run. What
   happens to the RTT max — and why?
3. Replace the display pulse period with 250 ms. What breaks first: the
   numbers, or the readability?
4. Make the alarm smarter: require 3 consecutive out-of-range *samples*
   (not ticks) before alarming. Where does that state live?

## Troubleshooting (the real diary)

- **`mkqnximage`: "You don't have a valid license"** — the license was not
  deployed in myQNX, or the Software Center hasn't synced it. Re-check
  Step 0.2 and run the Software Center's license sync.
- **`mkqnximage` says "Nothing to do" after you changed something** — it
  caches; rebuild with `--clean`.
- **Guest boots but networking is down** — the default image expects a
  host bridge for its virtio NIC. PulseWatch doesn't need networking; the
  serial console is enough.
- **Huge RTT spikes under QEMU** — expected without `/dev/kvm`. Check
  `ls -la /dev/kvm` on the host if you want the fast path.

## What you learned

You installed a commercial-grade RTOS for free, built its system image,
booted it under emulation, and wrote a program that uses the OS's native
IPC, pulses, priority scheduling and cycle-accurate timing — the same
primitives real QNX systems (cars, medical devices, robots) are built
from. That's the whole game; everything else is scale.
