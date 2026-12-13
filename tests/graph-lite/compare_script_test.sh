#!/usr/bin/env bash
# graph-lite/bench/compare.sh over fake benchmarks: a full comparison succeeds,
# a row missing from some rounds says so, and one that can never be compared
# fails the script instead of vanishing.
set -euo pipefail

compare=$1
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT

# bench <name> <body>: a fake benchmark; $n is how often it has run, from 1.
bench() {
  cat >"$dir/$1" <<EOF
#!/usr/bin/env bash
n=\$((\$(cat "$dir/$1.runs" 2>/dev/null || echo 0) + 1))
echo "\$n" >"$dir/$1.runs"
$2
EOF
  chmod +x "$dir/$1"
}

fail() {
  echo "compare_script_test: $1" >&2
  cat "$dir/out" >&2
  exit 1
}

# expect <status> <rounds> <baseline> <changed>: the output in $dir/out.
expect() {
  local status=0
  rm -f "$dir"/*.runs
  bash "$compare" "$2" "$dir/$3" "$dir/$4" >"$dir/out" 2>&1 || status=$?
  [ "$status" -eq "$1" ] || fail "$2 rounds of $3 against $4 exited $status, not $1"
}

# unpaired <baseline> <changed>: only one of them prints beta.
unpaired() {
  expect 1 3 "$1" "$2"
  grep -q 'beta.*no round' "$dir/out" || fail "a row without a pair went unreported"
  grep -Eq '^alpha +10\.0' "$dir/out" || fail "the comparable row was lost"
}

bench full 'echo "alpha 10.0 ms"; echo "beta 20.0 ms"'
bench faster 'echo "alpha 5.0 ms"; echo "beta 20.0 ms"'
bench flaky "echo 'alpha 10.0 ms'; [ \"\$n\" -eq 2 ] || echo 'beta 20.0 ms'"
bench tiring "[ \"\$n\" -eq 3 ] || echo 'alpha 10.0 ms'"
bench tiring_too "[ \"\$n\" -eq 3 ] || echo 'alpha 10.0 ms'"
bench partial 'echo "alpha 10.0 ms"'
bench silent 'echo "nothing to read"'

expect 0 3 full faster
grep -Eq '^alpha +10\.0 +5\.0 +0\.50$' "$dir/out" || fail "wrong ratio for alpha"
grep -Eq '^beta +20\.0 +20\.0 +1\.00$' "$dir/out" || fail "wrong ratio for beta"

expect 0 3 full flaky
grep -q 'beta.*2 of 3 rounds' "$dir/out" || fail "a missing round went unreported"

# Nobody printed anything in the last round: it was still asked for.
expect 0 3 tiring tiring_too # one run counter each
grep -q 'alpha.*2 of 3 rounds' "$dir/out" || fail "an empty round went unreported"

unpaired full partial
unpaired partial full
expect 1 3 silent silent

# A leading zero is still decimal, the same number to the loop and the report.
expect 0 010 full full
[ "$(cat "$dir/full.runs")" -eq 20 ] || fail "010 rounds were not ten"
! grep -q 'rounds)' "$dir/out" || fail "a complete comparison reported missing rounds"
for rounds in 0 -1 3x ""; do
  expect 64 "$rounds" full full
  grep -q 'rounds' "$dir/out" || fail "a bad round count was not named"
done
echo "compare.sh: ok"
