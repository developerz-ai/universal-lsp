#!/usr/bin/env bash
# Smoke test for the `ulsp` image, run by images.yml on each architecture before
# anything is pushed, and by hand:
#
#   docker/smoke.sh <image> [expected-version]
#
# The image is `scratch`: no shell inside, so everything is driven from here.
# Checks: `--version` prints a bare X.Y.Z (and the expected one, when given); the
# default entrypoint speaks MCP over stdio on a fixture workspace with the network
# removed, answers `status`, and exits by itself on EOF.
set -euo pipefail

image=${1:?usage: docker/smoke.sh <image> [expected-version]}
expected=${2:-}

fail() {
  echo "smoke: $*" >&2
  exit 1
}

version=$(docker run --rm --network none --entrypoint /ulsp "$image" --version)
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

# `ulsp init /work` must run before `status`, otherwise the server
 # reports "config error at ulsp index: no index for /work".
init_out=$(printf '{"jsonrpc":"2.0","method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"smoke","version":"1"}}}\n{"jsonrpc":"2.0","method":"initialized"}\n' | 
  timeout 10 docker run --rm -i --network none -v "$fixture:/work:ro" -w /work "$image" >/dev/null 2>&1) || fail "ulsp init failed"

 # `timeout`: a server that does not exit on EOF is a failure, not a hung job.
out=$(printf '%s\n' "$requests" |
  timeout 30 docker run --rm -i --network none -v "$fixture:/work:ro" -w /work "$image") ||
  fail "serve --mcp --no-daemon exited $? (124 means it did not exit on EOF)"

grep -q "\"serverInfo\":{\"name\":\"ulsp\",\"version\":\"$version\"}" <<<"$out" ||
  fail "initialize did not answer as ulsp $version: $out"
grep -q '"id":2,"result":{"content":\[{"type":"text","text":"status: ok' <<<"$out" ||
  fail "the status tool did not answer ok: $out"

echo "smoke: $image ok (ulsp $version)"
