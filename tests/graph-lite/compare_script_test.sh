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

# expect <status> <baseline> <changed>: output of three rounds in $dir/out.
expect() {
  local status=0
  rm -f "$dir"/*.runs
  bash "$compare" 3 "$dir/$2" "$dir/$3" >"$dir/out" 2>&1 || status=$?
  [ "$status" -eq "$1" ] || fail "$2 against $3 exited $status, not $1"
}

bench full 'echo "alpha 10.0 ms"; echo "beta 20.0 ms"'
bench faster 'echo "alpha 5.0 ms"; echo "beta 20.0 ms"'
bench flaky "echo 'alpha 10.0 ms'; [ \"\$n\" -eq 2 ] || echo 'beta 20.0 ms'"
bench partial 'echo "alpha 10.0 ms"'
bench silent 'echo "nothing to read"'

expect 0 full faster
grep -Eq '^alpha +10\.0 +5\.0 +0\.50$' "$dir/out" || fail "wrong ratio for alpha"
grep -Eq '^beta +20\.0 +20\.0 +1\.00$' "$dir/out" || fail "wrong ratio for beta"

expect 0 full flaky
grep -q 'beta.*2 of 3 rounds' "$dir/out" || fail "a missing round went unreported"

for pair in "full partial" "partial full"; do
  # shellcheck disable=SC2086 # two names on purpose
  expect 1 $pair
  grep -q 'beta.*no round' "$dir/out" || fail "a row without a pair went unreported"
  grep -Eq '^alpha +10\.0' "$dir/out" || fail "the comparable row was lost"
done

expect 1 silent silent
echo "compare.sh: ok"
