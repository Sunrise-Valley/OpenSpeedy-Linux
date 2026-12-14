#!/usr/bin/env bash
# OpenSpeedy Linux test suite
set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

LIB="$ROOT/build/libopenspeedy.so"
CTL="$ROOT/build/speedctl"
FAILURES=0

cleanup() {
    "$CTL" reset >/dev/null 2>&1 || true
}
trap cleanup EXIT

pass() { echo "PASS: $*"; }
fail() { echo "FAIL: $*"; FAILURES=$((FAILURES + 1)); }

in_range() {
    # in_range <value> <low> <high>
    awk -v v="$1" -v lo="$2" -v hi="$3" 'BEGIN { exit !(v >= lo && v <= hi) }'
}

"$CTL" reset >/dev/null || { echo "cannot initialize shared memory"; exit 1; }

echo "=== 1. Baseline (no speed change) ==="
if ./build/test_hooks 1.0; then pass "baseline hooks"; else fail "baseline hooks"; fi

echo ""
echo "=== 2. 2x speed ==="
"$CTL" set 2.0 >/dev/null
if LD_PRELOAD="$LIB" ./build/test_hooks 2.0; then pass "2x hooks"; else fail "2x hooks"; fi
"$CTL" reset >/dev/null

echo ""
echo "=== 3. 0.5x speed ==="
"$CTL" set 0.5 >/dev/null
if LD_PRELOAD="$LIB" ./build/test_hooks 0.5; then pass "0.5x hooks"; else fail "0.5x hooks"; fi
"$CTL" reset >/dev/null

echo ""
echo "=== 4. Dynamic multiplier changes (continuity) ==="
if LD_PRELOAD="$LIB" ./build/test_dynamic "$CTL"; then
    pass "dynamic transitions"
else
    fail "dynamic transitions"
fi

echo ""
echo "=== 5. test_time output at 2x ==="
"$CTL" set 2.0 >/dev/null
OUT=$(LD_PRELOAD="$LIB" ./build/test_time)
echo "$OUT"
MONO=$(echo "$OUT" | awk '/CLOCK_MONOTONIC/ { print $3 }')
REAL=$(echo "$OUT" | awk '/CLOCK_REALTIME/ { print $3 }')
if in_range "$MONO" 0.85 1.20 && in_range "$REAL" 0.35 0.70; then
    pass "test_time monotonic ~1.0s realtime ~0.5s"
else
    fail "test_time values (mono=$MONO real=$REAL)"
fi

echo ""
echo "=== 6. speedctl run ==="
OUT=$("$CTL" run ./build/test_time)
echo "$OUT"
MONO=$(echo "$OUT" | awk '/CLOCK_MONOTONIC/ { print $3 }')
REAL=$(echo "$OUT" | awk '/CLOCK_REALTIME/ { print $3 }')
if in_range "$MONO" 0.85 1.20 && in_range "$REAL" 0.35 0.70; then
    pass "speedctl run applies LD_PRELOAD"
else
    fail "speedctl run values (mono=$MONO real=$REAL)"
fi
"$CTL" reset >/dev/null

echo ""
echo "=== 7. Argument validation ==="
for bad in 0 -1 nan inf abc 2000 1001 0.0005 ""; do
    if "$CTL" set "$bad" >/dev/null 2>&1; then
        fail "speedctl accepted invalid multiplier '$bad'"
    else
        pass "rejected invalid multiplier '$bad'"
    fi
done

echo ""
echo "=== 8. status command ==="
if "$CTL" status | grep -q "Multiplier:"; then
    pass "status reports multiplier"
else
    fail "status output"
fi

echo ""
if [ "$FAILURES" -eq 0 ]; then
    echo "All tests passed."
    exit 0
else
    echo "$FAILURES test group(s) failed."
    exit 1
fi
