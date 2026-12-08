# Devpost submission draft — QNX Global Hackathon

> DRAFT — for kakang's review. Nothing here has been submitted.
> Deadline: 15 Dec 2026, 14:00 ET (= 16 Dec 02:00 WIB).

## Project name
PulseWatch — your first real-time program on QNX 8.0

## Tagline
A tiny vitals monitor that teaches QNX the QNX way: native message
passing, timer pulses, fixed-priority threads, and latency you measure
instead of guess.

## Category
**Developer Tooling & Host Tools**
(Plus the bonus field: **Best Codelab / Tutorial** — codelab URL below.)

## Inspiration
QNX Everywhere made a professional RTOS free, but most newcomers bounce
off the same wall: the SDK is huge, the docs assume embedded experience,
and "hello world" doesn't teach you what makes QNX *QNX*. PulseWatch is
the missing second step — a program small enough to read in one sitting
that still uses the real primitives, and produces real numbers on your
own machine.

## What it does
PulseWatch simulates a patient monitor on QNX 8.0 (QEMU x86_64):

- Three sensor threads — heart rate (4 Hz), SpO2 (1 Hz), temperature
  (0.5 Hz) — each at its own SCHED_FIFO priority, send readings to a
  monitor thread using QNX **native message passing**
  (MsgSend/MsgReceive/MsgReply).
- A kernel timer delivers a **pulse** into the same channel every second;
  that pulse drives the one-line-per-second display.
- Every MsgSend round trip is timed with **ClockCycles()**; the display
  shows live IPC round-trip avg/max, and the end-of-run summary reports
  min/avg/max per sensor plus total messages handled.
- Mid-run, the patient goes tachycardic (HR > 130 bpm): the alarm path
  fires, then the patient recovers — so a 20-second demo shows normal
  operation, an alarm, and a summary.

## How we built it
One C file (~410 lines) with the SDP 8.0 toolchain (`qcc
-Vgcc_ntox86_64`), shipped inside a `mkqnximage`-built QEMU system image
(`/system/bin/pulsewatch`). The repo includes the full build/run path and
a step-by-step codelab (CODELAB.md) that takes a beginner from the free
license to reading their own latency numbers.

## Where is the QNX? (evidence of QNX use — for reviewers)
- `src/pulsewatch.c`: ChannelCreate / ConnectAttach / MsgSend /
  MsgReceive / MsgReply, SIGEV_PULSE_INIT + timer_create pulses,
  ClockCycles(), SYSPAGE_ENTRY(qtime), SCHED_FIFO priorities.
- `Makefile`: builds with `qcc -Vgcc_ntox86_64` (SDP 8.0).
- `image/system_files.custom.snippet`: the mkqnximage integration that
  puts the binary in the QNX system image.
- `docs/sample-run.txt`: captured output from a real run on QNX 8.0.0
  x86_64 in QEMU (`uname -a`: QNX noname 8.0.0 ... x86pc x86_64).
- Build/run instructions in README.md list QNX version (8.0), target
  (QEMU x86_64) and toolchain (qcc / gcc_ntox86_64).

## Challenges we ran into
License deployment and image building are the real beginner wall (our
codelab's troubleshooting section comes from the actual build diary,
including the license-file and `mkqnximage --clean` gotchas). Under
QEMU without KVM, latency numbers are inflated — we kept them anyway and
explain why in the README: the tool measures the target it runs on.

## What's next
A resource-manager version (sensors as separate processes talking to a
`/dev/pulsewatch` server) and a Raspberry Pi 5 run to compare latency
against the emulated numbers.

## Links (fill in at submit time)
- Public repo: TODO (publish pulsewatch-repo, MIT license at top level)
- Codelab: TODO (CODELAB.md in repo / dev.to mirror) — goes in the
  Best Codelab/Tutorial bonus field
- Demo video: **TODO — record < 3 min screen capture of the QEMU run
  (boot → `pulsewatch 30` → alarm → summary), upload public to YouTube**
