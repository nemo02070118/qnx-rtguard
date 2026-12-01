#!/bin/bash
# rtguard boundary test suite. Run: make test (or ./tests/run_tests.sh)
cd "$(dirname "$0")/.." || exit 1
BIN=./rtguard
PASS=0; FAIL=0
ok()   { PASS=$((PASS+1)); echo "PASS: $1"; }
bad()  { FAIL=$((FAIL+1)); echo "FAIL: $1"; }
# expect_fail <name> <args...> : binary must exit non-zero
expect_fail() { local name="$1"; shift; if "$BIN" "$@" >/dev/null 2>&1; then bad "$name (exited 0)"; else ok "$name"; fi }
# expect_ok <name> <args...> : binary must exit 0 and print report
expect_ok()   { local name="$1"; shift; if "$BIN" "$@" >/tmp/rtg_out.txt 2>/dev/null && grep -q "rtguard report" /tmp/rtg_out.txt; then ok "$name"; else bad "$name"; fi }
field() { grep "worker $1:" /tmp/rtg_out.txt | sed -E "s/.*$2 ([0-9]+).*/\1/"; }

# 1. strict compile, zero warnings
if cc -O2 -Wall -Wextra -Werror -pthread -o /tmp/rtg_strict rtguard.c 2>/tmp/rtg_warn.txt && [ ! -s /tmp/rtg_warn.txt ]; then ok "strict compile -Werror clean"; else bad "strict compile"; fi

# 2. default rig runs
expect_ok "default 3-worker run"
grep -q "events recorded:" /tmp/rtg_out.txt && ok "default prints event count" || bad "default event count"

# 3. single fast worker actually checks in
"$BIN" --workers 1 --periods 20 --runtime 1 >/tmp/rtg_out.txt 2>/dev/null
CI=$(field 0 checkins); [ "${CI:-0}" -gt 10 ] && ok "single worker checkins ($CI)" || bad "single worker checkins ($CI)"

# 4. stall injection is caught and attributed to the stalled worker
"$BIN" --workers 2 --periods 50,1000 --runtime 2 --stall 0:500:400 >/tmp/rtg_out.txt 2>/dev/null
M0=$(field 0 misses); M1=$(field 1 misses)
[ "${M0:-0}" -ge 3 ] && ok "stall detected (worker0 misses=$M0)" || bad "stall detected (worker0 misses=$M0)"
[ "${M0:-0}" -gt "${M1:-0}" ] && ok "misses attributed to stalled worker (w1=$M1)" || bad "attribution (w0=$M0 w1=$M1)"

# 5. event log is exactly consistent with the miss counters
"$BIN" --workers 2 --periods 50,1000 --runtime 2 --stall 0:500:400 --events >/tmp/rtg_out.txt 2>/dev/null
TOT=$(grep "total deadline misses:" /tmp/rtg_out.txt | sed -E 's/.*: ([0-9]+)/\1/')
EV=$(grep "events recorded:" /tmp/rtg_out.txt | sed -E 's/.*: ([0-9]+)/\1/')
NLOG=$(grep -c "deadline missed by" /tmp/rtg_out.txt)
[ "$TOT" = "$EV" ] && [ "$EV" = "$NLOG" ] && ok "event log consistent (misses=events=logged=$TOT)" || bad "event consistency (tot=$TOT ev=$EV log=$NLOG)"

# 6-13. invalid inputs are rejected
expect_fail "period 0 rejected"        --periods 0 --runtime 1
expect_fail "period below min rejected" --periods 4 --runtime 1
expect_fail "period above max rejected" --periods 99999999 --runtime 1
expect_fail "workers 0 rejected"       --workers 0
expect_fail "workers 33 rejected"      --workers 33
expect_fail "runtime 0 rejected"       --runtime 0
expect_fail "period count mismatch"    --workers 3 --periods 50,100 --runtime 1
expect_fail "stall worker out of range" --workers 2 --runtime 2 --stall 5:100:100
expect_fail "stall past runtime"       --workers 1 --runtime 1 --stall 0:5000:100
expect_fail "stall zero duration"      --workers 1 --runtime 2 --stall 0:100:0
expect_fail "unknown option rejected"  --bogus
expect_fail "non-numeric workers"      --workers abc

# 14. extremes that must still work
expect_ok "max workers (32)"  --workers 32 --runtime 1
expect_ok "min period (5 ms)" --periods 5 --runtime 1
expect_ok "periods define workers" --periods 40,80 --runtime 1

# 15. help
"$BIN" --help >/dev/null 2>&1 && ok "--help exits 0" || bad "--help"

echo "----"
echo "tests: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
