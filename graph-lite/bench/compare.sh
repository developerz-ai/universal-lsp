#!/usr/bin/env bash
# Two builds of one benchmark, compared fairly: run alternately, the order
# swapped every round, so a change in the machine's load falls on both.
#
#   graph-lite/bench/compare.sh <rounds> <baseline binary> <changed binary> [args...]
#
# Prints, per row, each side's fastest time and the median over rounds of
# changed / baseline; fails when a row has no round to compare.
# Pin both to one core with `taskset -c N` in front.
# Reads the rows "name  <number> ms" every benchmark here prints.
set -euo pipefail

if [ $# -lt 3 ]; then
  sed -n '2,11s/^# \{0,1\}//p' "$0" >&2
  exit 64
fi
if [[ ! $1 =~ ^0*[1-9][0-9]*$ ]]; then
  echo "compare.sh: rounds must be a positive whole number, not '$1'" >&2
  exit 64
fi
rounds=$((10#$1)) # decimal, whatever zeros lead it
baseline=$2
changed=$3
shift 3

out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT

# One run, as lines "<side> <round> <row> <ms>".
run() {
  "$3" "${@:4}" | awk -v side="$1" -v round="$2" '
    / ms/ && $2 + 0 > 0 { print side, round, $1, $2; next }
    /^warm load:/ { sub(/,$/, "", $4); print side, round, "warm_load", $4 }
    /^[a-z_]+ +[0-9]+ +[0-9.]+ +[0-9]+/ { print side, round, $1, $3 }' >>"$out/rows"
}

for ((round = 1; round <= rounds; ++round)); do
  if ((round % 2)); then
    run a "$round" "$baseline" "$@"
    run b "$round" "$changed" "$@"
  else
    run b "$round" "$changed" "$@"
    run a "$round" "$baseline" "$@"
  fi
done

# A row one side printed and the other did not is said, never dropped: fewer
# pairs than rounds is noted beside the ratio, none at all fails the script.
# The awk macOS ships reads a bare `?:` in a print list as a syntax error.
touch "$out/rows"
awk -v rounds="$rounds" '
  { row = $3; ms = $4 + 0; at[$1, $2, row] = ms
    if (!(row in seen)) { seen[row] = 1; order[++rows] = row }
    if (!(($1, row) in best) || ms < best[$1, row]) best[$1, row] = ms }
  END {
    if (!rows) { print "neither benchmark printed a row this script reads"; exit 1 }
    printf "%-28s %12s %12s %16s\n", "row", "baseline ms", "changed ms", "median ratio"
    for (i = 1; i <= rows; ++i) {
      row = order[i]; n = 0
      for (r = 1; r <= rounds; ++r)
        if ((("a", r, row) in at) && (("b", r, row) in at)) ratio[++n] = at["b", r, row] / at["a", r, row]
      if (!n) { printf "%-28s no round has both sides\n", row; failed = 1; continue }
      for (j = 2; j <= n; ++j)
        for (k = j; k > 1 && ratio[k] < ratio[k - 1]; --k) { t = ratio[k]; ratio[k] = ratio[k - 1]; ratio[k - 1] = t }
      median = n % 2 ? ratio[(n + 1) / 2] : (ratio[n / 2] + ratio[n / 2 + 1]) / 2
      printf "%-28s %12.1f %12.1f %16.2f%s\n", row, best["a", row], best["b", row], median, (n < rounds ? "  (" n " of " rounds " rounds)" : "")
    }
    exit failed
  }' "$out/rows"
