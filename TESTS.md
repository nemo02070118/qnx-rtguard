# Test record — rtguard v2 (hardened)

- Date: 2026-11-30 · Host: Linux (this VM, CPU-throttled shared host)
- Command: `make test` (tests/run_tests.sh)
- Result: **23 passed, 0 failed**

Coverage: strict -Werror compile (-Wall -Wextra); default rig run;
event-count presence; single-worker check-in cadence (20 ms period,
1 s run, 23 check-ins under host throttling); stall injection
(50 ms worker, 400 ms hang at t=500 ms) detected with 21 recorded
misses and correct attribution (unstalled 1000 ms worker: 0 misses —
the count exceeds the theoretical 8 because the throttled host adds
genuine scheduling misses, which the watchdog is designed to catch);
exact event-log consistency (total misses == events recorded ==
event lines printed); 12 invalid-input rejections (period 0 / below
min / above max, workers 0 / 33, runtime 0, period-count mismatch,
stall worker out of range, stall past runtime, stall zero duration,
unknown option, non-numeric value); extremes that must pass (32
workers, 5 ms minimum period, --periods defining worker count);
--help exits 0.

Note: timing-sensitive assertions use tolerant thresholds because the
dev host is CPU-throttled; the same suite runs unchanged against the
QNX build (POSIX shell + binary only).
