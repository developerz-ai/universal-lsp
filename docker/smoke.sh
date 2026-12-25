#!/usr/bin/env bash
# Smoke test for the `ulsp` image, run by images.yml on each architecture before
# anything is pushed, and by hand:
#
#   docker/smoke.sh <image> [expected-version]
#
# The image is `scratch`: no shell inside, so everything is driven from here.
# Checks: `--version` prints a bare X.Y.Z (and the expected one, when given); without
# arguments it speaks MCP over stdio on a fixture workspace with the network
# removed, answers `status`, and exits by itself on EOF; with arguments it is the
# command line, on a read-only checkout and a cache kept between two runs.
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

# `timeout`: a server that does not exit on EOF is a failure, not a hung job.
out=$(printf '%s\n' "$requests" |
  timeout 30 docker run --rm -i --network none -v "$fixture:/work:ro" -w /work "$image") ||
  fail "serve --mcp --no-daemon exited $? (124 means it did not exit on EOF)"

grep -q "\"serverInfo\":{\"name\":\"ulsp\",\"version\":\"$version\"}" <<<"$out" ||
  fail "initialize did not answer as ulsp $version: $out"
grep -q '"id":2,"result":{"content":\[{"type":"text","text":"status: ok' <<<"$out" ||
  fail "the status tool did not answer ok: $out"

# promote-latest.sh tries the published image again, and up to 1.2.0 the whole of `serve`
# was the entry point: such an image has no default command, and takes none.
if [ "$(docker image inspect -f '{{json .Config.Cmd}}' "$image")" = null ]; then
  echo "smoke: $image ok (ulsp $version, which takes no command)"
  exit 0
fi

cache=$(mktemp -d)
trap 'rm -rf "$fixture" "$cache"' EXIT
batch() {
  docker run --rm --network none --user "$(id -u)" -v "$fixture:/work:ro" -w /work \
    -v "$cache:/cache" -e XDG_CACHE_HOME=/cache "$image" "$@"
}
batch init || fail "init on a read-only checkout exited $?"
batch search greet | grep -q 'hello.py:1' || fail "search did not find greet"

echo "smoke: $image ok (ulsp $version)"
