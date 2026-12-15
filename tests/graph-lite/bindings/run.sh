#!/usr/bin/env bash
# Runs the language bindings' tests against one built graph-lite shared library.
#
#   GRAPH_LITE_LIBRARY=/abs/path/to/libgraph-lite.so tests/graph-lite/bindings/run.sh [suite...]
#
# Suites: abi python ruby javascript rust. With none named, all of them run.
# A suite whose toolchain is missing FAILS: a skipped binding is an untested one.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo="$(cd "$here/../../.." && pwd)"

if [[ -z "${GRAPH_LITE_LIBRARY:-}" ]]; then
    echo "run.sh: GRAPH_LITE_LIBRARY is not set. Build graph-lite as a shared library and set it" \
        "to the library's absolute path, e.g. $repo/build/graph-lite-standalone/libgraph-lite.so" >&2
    exit 2
fi
if [[ "$GRAPH_LITE_LIBRARY" != /* || ! -f "$GRAPH_LITE_LIBRARY" ]]; then
    echo "run.sh: GRAPH_LITE_LIBRARY is '$GRAPH_LITE_LIBRARY', which is not an absolute path to a file." >&2
    exit 2
fi
export GRAPH_LITE_LIBRARY
library_dir="$(dirname "$GRAPH_LITE_LIBRARY")"

need() {
    command -v "$1" >/dev/null || {
        echo "run.sh: the '$2' suite needs '$1' on PATH." >&2
        exit 2
    }
}

run_abi() {
    need bun abi
    (cd "$repo" && bun test tests/graph-lite/bindings)
}

run_python() {
    need python3 python
    (cd "$repo/bindings/python" && PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s tests)
}

run_ruby() {
    need ruby ruby
    (cd "$repo/bindings/ruby" && ruby -Ilib -e 'Dir["test/*_test.rb"].sort.each { |file| require_relative file }')
}

run_javascript() {
    need bun javascript
    (cd "$repo/bindings/javascript" && bun test)
}

run_rust() {
    need cargo rust
    # The loader resolves the library by name at run time, on every platform's own variable.
    (cd "$repo/bindings/rust" &&
        CARGO_TARGET_DIR="${CARGO_TARGET_DIR:-$repo/build/bindings-rust}" \
            LD_LIBRARY_PATH="$library_dir${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
            DYLD_LIBRARY_PATH="$library_dir${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}" \
            cargo test --workspace)
}

suites=("$@")
[[ ${#suites[@]} -gt 0 ]] || suites=(abi python ruby javascript rust)
for suite in "${suites[@]}"; do
    case "$suite" in
    abi | python | ruby | javascript | rust) ;;
    *)
        echo "run.sh: unknown suite '$suite'. Suites: abi python ruby javascript rust." >&2
        exit 2
        ;;
    esac
    echo "== $suite =="
    "run_$suite"
done
