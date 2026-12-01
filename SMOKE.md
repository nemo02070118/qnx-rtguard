# Smoke record — 2026-11-30
- `make` builds clean with gcc 13 (-Wall -Wextra, no warnings).
- `./rtguard` runs 3 s and prints a per-worker report. On this shared, CPU-throttled VM the 50 ms loop genuinely misses deadlines (worst late ~58 ms) — the watchdog detects and quantifies every miss, which is the function being demonstrated. Deadline statistics are environment-dependent by design: the same binary built with qcc measures the real jitter of the QNX target/QEMU.
- QNX build not yet run: needs QNX SDP 8.0 (free non-commercial licence via QNX Everywhere) — account step listed in kit/PLAN.md.

## v2 (hardened) — 2026-11-30
- rtguard.c rewritten: CLI configuration (--workers/--periods/
  --runtime/--stall/--scan-ms/--events) with full validation,
  absolute-time worker pacing (clock_nanosleep TIMER_ABSTIME, no
  drift), fault injection, and a 512-entry deadline-miss event ring
  log. v1 source kept as rtguard.c.v1.bak.
- `make` zero warnings; `make test` = 23/23 PASS (see TESTS.md).
- Default rig output unchanged in shape (report + total + RESULT
  line), plus an "events recorded" line.
- QNX build still pending SDP 8.0 (account step) — run
  kit/QNX-BUILD-CHECKLIST.md when it lands.
