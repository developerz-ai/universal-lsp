#!/usr/bin/env bash
# Smoke test for the `ulsp` image, run by scripts/release/image.ts before any tag names it,
# on each architecture, and by hand:
#
#   docker/smoke.sh <image> [expected-version]
#
# The image is `scratch`: no shell inside, so everything is driven from here.
# Checks: `--version` prints a bare X.Y.Z (and the expected one, when given); without
# arguments it speaks MCP over stdio on a fixture workspace with the network
# removed, answers `status`, and exits by itself on EOF; with arguments it is the
# command line, on a read-only checkout and a cache kept between two runs. And it does so
# for a user the image has never heard of, who is told nothing about a cache.
set -euo pipefail

image=${1:?usage: docker/smoke.sh <image> [expected-version]}
expected=${2:-}

fail() {
  echo "smoke: $*" >&2
  exit 1
}

version=$(docker run --rm --network none "$image" --version)
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || fail "--version printed '$version', not a bare X.Y.Z"
if [ -n "$expected" ] && [ "$version" != "$expected" ]; then
  fail "--version printed '$version', expected '$expected'"
fi

fixture=$(mktemp -d)
trap 'rm -rf "$fixture"' EXIT
chmod 755 "$fixture"
printf 'def greet(name):\n    return "hello " + name\n' >"$fixture/hello.py"

requests=$(
  cat <<'JSON'
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"smoke","version":"1"}}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"status","arguments":{}}}
JSON
)

# `timeout`: a server that does not exit on EOF is a failure, not a hung job.
out=$(printf '%s\n' "$requests" |
  timeout 30 docker run --rm -i --network none -v "$fixture:/work:ro" -w /work "$image") ||
  fail "serve --mcp --no-daemon exited $? (124 means it did not exit on EOF)"

grep -q "\"serverInfo\":{\"name\":\"ulsp\",\"version\":\"$version\"}" <<<"$out" ||
  fail "initialize did not answer as ulsp $version: $out"
grep -q '"id":2,"result":{"content":\[{"type":"text","text":"status: ok' <<<"$out" ||
  fail "the status tool did not answer ok: $out"

cache=$(mktemp -d)
trap 'rm -rf "$fixture" "$cache"' EXIT
batch() {
  docker run --rm --network none --user "$(id -u)" -v "$fixture:/work:ro" -w /work \
    -v "$cache:/cache" -e XDG_CACHE_HOME=/cache "$image" "$@"
}
batch init || fail "init on a read-only checkout exited $?"
batch search greet | grep -q 'hello.py:1' || fail "search did not find greet"

# `--user`, as Kubernetes's runAsNonRoot and most hardening guides ask: that user owns nothing in
# the image. Up to 1.4.0 each tool call failed then: "cannot create cache directory '/.cache/ulsp'".
# The last is a new volume, which takes the mode of the image's own directory.
volume="ulsp-smoke-$$"
trap 'rm -rf "$fixture" "$cache"; docker volume rm -f "$volume" >/dev/null' EXIT
for options in "" "--read-only --tmpfs /cache" "-v $volume:/cache"; do
  read -ra given <<<"$options"
  docker run --rm --network none --user 12345:12345 ${given[@]+"${given[@]}"} \
    -v "$fixture:/work:ro" -w /work "$image" init --no-marker ||
    fail "init as another user, with '$options', exited $?"
done

echo "smoke: $image ok (ulsp $version)"
