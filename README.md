# PulseWatch — your first real-time program on QNX 8.0

PulseWatch is a tiny simulated patient monitor that runs on **QNX 8.0** and
exists to teach — by doing — the four things that make QNX programming
different from ordinary POSIX programming:

1. **Native message passing** — `ChannelCreate` / `ConnectAttach` /
   `MsgSend` / `MsgReceive` / `MsgReply` between threads.
2. **Timer pulses** — a kernel timer delivers `SIGEV_PULSE` pulses into the
   same channel; the display loop is pulse-driven, not sleep-driven.
3. **Fixed-priority preemptive threads** — `SCHED_FIFO` threads at
   priorities 15 / 14 / 11 / 9.
4. **Measured, not guessed, latency** — every `MsgSend` round trip is timed
   with the CPU timestamp counter (`ClockCycles()`).

Three sensor threads (heart rate 4 Hz, SpO2 1 Hz, temperature 0.5 Hz) send
readings to a monitor thread, which prints one status line per second. Half
way through each run the heart-rate sensor simulates a tachycardia episode
(HR climbs past 130 bpm), so the monitor's alarm path fires — then the
patient recovers. A run ends with a summary: messages handled per sensor,
IPC round-trip min/avg/max, and alarm count.

```
[t= 12s] HR 122 bpm | SpO2  98 % | Temp 36.8 C | msgs   60 | IPC RTT avg  218.4 us max  472.1 us | *** ALARM: HR out of range *** | trace :::::::::-=+*###
[t= 13s] HR 128 bpm | SpO2  98 % | Temp 36.8 C | msgs   65 | IPC RTT avg  217.7 us max  472.1 us | *** ALARM: HR out of range *** | trace ::::::-=+*###%%%
```

Full captured output: [docs/sample-run.txt](docs/sample-run.txt).

> **About the latency numbers:** the sample run was captured in QEMU with
> no KVM (pure software emulation) on a small shared host, which inflates
> and jitters the figures. On real hardware, QNX IPC round trips are far
> lower. The point of PulseWatch is that the numbers are *measured on the
> target*, whatever the target is — run it on your own machine and compare.

## Build & run

### Toolchain / target (exact)

| | |
|---|---|
| **QNX version** | QNX SDP **8.0** (QNX Everywhere, non-commercial license) |
| **Target** | **QEMU x86_64** (`qemu-system-x86_64`, image built with `mkqnximage --type=qemu --arch=x86_64`) |
| **Toolchain** | `qcc` from SDP 8.0, target `gcc_ntox86_64` (GCC 12.2.0) |
| **Host used here** | Linux x86_64 (any SDP 8.0 host works) |

### 1. Build the program (host)

```sh
source <your-sdp-path>/qnxsdp-env.sh   # sets QNX_HOST/QNX_TARGET, PATH
make                                    # produces ./pulsewatch (QNX x86_64 ELF)
```

### 2. Put it into the QEMU image

`mkqnximage` assembles the bootable QNX disk image. Add PulseWatch to the
image's system partition by appending the one line in
[image/system_files.custom.snippet](image/system_files.custom.snippet) to
your image project's `local/snippets/system_files.custom` (adjust the host
path), then rebuild:

```sh
cd <your-mkqnximage-project>
mkqnximage --clean --noprompt
```

This lands the binary at `/system/bin/pulsewatch` in the guest, which is on
the guest's default `PATH`.

### 3. Boot and run (guest)

Boot the image (this is the command `mkqnximage`'s own runimage script
uses, with the serial console on a Unix socket):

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

At the guest shell:

```sh
pulsewatch 20        # run for 20 seconds (default 30, range 5–600)
```

## Where is the QNX in this? (evidence of QNX use)

- `src/pulsewatch.c` uses QNX-native APIs that do not exist in POSIX:
  `ChannelCreate`, `ConnectAttach`, `MsgSend`, `MsgReceive`, `MsgReply`,
  `SIGEV_PULSE_INIT` + `timer_create()` pulses, `ClockCycles()`, and the
  system page (`SYSPAGE_ENTRY(qtime)->cycles_per_sec`, `_syspage_ptr->num_cpu`).
- The `Makefile` builds with the SDP's `qcc -Vgcc_ntox86_64`.
- `image/system_files.custom.snippet` + the `mkqnximage` flow above build
  the QNX system image the program ships in.
- `docs/sample-run.txt` is a real captured run on QNX 8.0.0 x86_64
  (`uname -a`: `QNX noname 8.0.0 ... x86pc x86_64`).

## Learn it step by step

[CODELAB.md](CODELAB.md) is a beginner codelab that walks the whole path —
free license → install the SDP → build & boot the QEMU image → write,
compile, ship and run PulseWatch → read what the latency numbers mean.
No embedded experience assumed.

## License

MIT — see [LICENSE](LICENSE).
