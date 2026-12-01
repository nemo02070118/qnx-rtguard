# rtguard — real-time heartbeat watchdog & deadline-miss detector

A supervisor component for safety-critical real-time systems, built for
**QNX 8.0**. Worker threads (a control loop, a sensor-fusion loop, a
telemetry loop) must check in before per-worker deadlines; rtguard counts
every missed deadline, records it in a timestamped event ring log, and
tracks worst-case lateness per worker. All shared state is guarded by a
**priority-inheritance mutex** (`PTHREAD_PRIO_INHERIT`), so a low-priority
worker can never block a high-priority one indefinitely — the classic
priority-inversion failure that has bitten real spacecraft and medical
devices, and the failure QNX's priority-inheritance support exists to
prevent.

Workers pace themselves with absolute-time sleeps (`clock_nanosleep` with
`TIMER_ABSTIME`), so the check-in cadence does not drift the way
relative-sleep loops do.

Category: **Robotics & Medical** (QNX Global Hackathon).

## Why a real-time OS is the point

A general-purpose OS can tell you a loop was "usually" on time. In a robot
or an infusion pump, the one late iteration is the accident. rtguard turns
deadline behaviour into measured evidence — miss counts, worst lateness,
and a replayable event log — on an OS (QNX 8.0) whose scheduler and
priority inheritance make those numbers meaningful and bounded.

## QNX connection (evidence map for reviewers)

- `rtguard.c` builds unchanged with the QNX SDP 8.0 toolchain (`qcc`);
  QNX is POSIX-certified and rtguard uses only POSIX APIs on the portable
  path.
- The QNX-specific fast path is isolated in `rtguard.c` behind
  `#ifdef __QNX__`: supervisor wakeups delivered as **QNX pulses**
  (`ChannelCreate` / `MsgReceivePulse`) instead of polling.
- Priority inheritance is requested through the POSIX mutex protocol
  attribute, which QNX's kernel implements natively.
- Build/run instructions for the QNX target (QEMU x86_64) are below; the
  demo video shows `uname -a` on the target before the run.

## Build & run

### Linux (development)

```sh
make            # cc -O2 -Wall -Wextra -pthread
./rtguard       # reference rig: 3 workers, 50/100/250 ms, 3 s
make test       # 23-case boundary test suite
```

### QNX 8.0 (QEMU x86_64 target)

Prerequisites: QNX SDP 8.0 installed via QNX Everywhere (free
non-commercial licence), QEMU target image from the SDP.

```sh
source ~/qnx800/qnxsdp-env.sh        # SDP 8.0 environment
make CC=qcc                          # cross-build with the QNX compiler
# copy ./rtguard into the QEMU image (scp / mkqnximage / shared folder),
# then on the target:
./rtguard --runtime 10 --events
```

- **QNX version:** SDP 8.0 · **Target:** QEMU x86_64 (any QNX 8.0 target
  works; the code is target-independent POSIX) · **Toolchain:** `qcc`
  from QNX SDP 8.0.

## Usage

```
rtguard [--workers N] [--periods ms,ms,...] [--runtime S]
        [--stall ID:AT_MS:DUR_MS]... [--scan-ms MS] [--events]
```

| Option | Meaning | Limits |
|---|---|---|
| `--workers N` | worker threads | 1..32 (default 3) |
| `--periods LIST` | per-worker period, ms | each 5..60000; count must match workers |
| `--runtime S` | run length, seconds | 1..3600 (default 3) |
| `--stall ID:AT:DUR` | inject one hang into worker ID at AT ms for DUR ms | repeatable |
| `--scan-ms MS` | supervisor scan interval | 1..100 (default 5) |
| `--events` | print the deadline-miss event ring log | last 512 events kept |

Invalid input is rejected with exit code 2 and a message — a watchdog
that silently accepts a nonsense configuration would be worse than none.

### The demo that matters

```sh
./rtguard --workers 2 --periods 50,1000 --runtime 2 --stall 0:500:400 --events
```

Worker 0 (a 50 ms control loop) hangs for 400 ms at t=500 ms. The
supervisor catches every missed deadline, attributes them to worker 0,
and the event log replays exactly when each deadline was missed and by
how much — while the 1 s telemetry worker is unaffected.

## Sample output

```
rtguard report (2s run, 2 workers)
worker 0: period 50 ms, checkins 31, deadline misses 8, worst late 47.31 ms
worker 1: period 1000 ms, checkins 2, deadline misses 0, worst late 0.00 ms
total deadline misses: 8
events recorded: 8
RESULT: MISSES DETECTED (watchdog works)
```

(Numbers are environment-dependent by design: the same binary built with
`qcc` measures the real jitter of the QNX target.)

## Tests

`make test` runs `tests/run_tests.sh`: strict `-Werror` compile, default
rig, check-in cadence, stall detection and attribution, exact
event-log/miss-counter consistency, 12 invalid-input rejections, and the
configuration extremes (32 workers, 5 ms minimum period). All 23 cases
pass on Linux; the suite is POSIX-shell + the binary only, so it runs
unchanged against the QNX build.

## Licence

MIT — see `LICENSE`.
