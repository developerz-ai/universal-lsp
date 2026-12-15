# graph-lite bindings

Wrappers over graph-lite's C ABI (`graph-lite/include/graph-lite.h`) for other
languages. Each loads the shared library through its runtime's own FFI — no C
or C++ shim — binds **every** exported entry point, and is tested against a
real built library.

| Directory                    | Language         | FFI          | Package                         | Test runner  |
| ---------------------------- | ---------------- | ------------ | ------------------------------- | ------------ |
| [`python/`](python/)         | Python ≥ 3.9     | `ctypes`     | `graph_lite`                    | `unittest`   |
| [`ruby/`](ruby/)             | Ruby ≥ 3.1       | `fiddle`     | `graph_lite`                    | `minitest`   |
| [`javascript/`](javascript/) | TypeScript (Bun) | `bun:ffi`    | `graph-lite`                    | `bun test`   |
| [`rust/`](rust/)             | Rust ≥ 1.70      | `extern "C"` | `graph-lite-sys` + `graph-lite` | `cargo test` |

Design, semantics shared by all four, and examples:
[`docs/graph-lite/bindings.md`](../docs/graph-lite/bindings.md).

None of them needs a third-party package: `ctypes` and `unittest` are Python's
standard library, `fiddle` and `minitest` ship with Ruby, `bun:ffi` is built
into Bun, and the Rust crates have no dependencies.

## Build the library

graph-lite builds SHARED by default:

```bash
cmake -S graph-lite -B build/graph-lite-standalone -G Ninja
cmake --build build/graph-lite-standalone
export GRAPH_LITE_LIBRARY="$PWD/build/graph-lite-standalone/libgraph-lite.so"
```

(`libgraph-lite.dylib` on macOS, `graph-lite.dll` on Windows. The repository's
`dev` preset builds the same library at `build/dev/graph-lite/`.) A build
configured with `GRAPH_LITE_LIBRARY_TYPE=STATIC` has nothing an FFI can load.

`GRAPH_LITE_LIBRARY` is the library's full path. Python, Ruby and Bun read it
at first use; without it they fall back to the platform loader's search, or you
call `load_library(path)` / `loadLibrary(path)` yourself. The Rust `-sys` crate
reads it at build time and links that exact file.

The library is bound once per process: loading a second, different path raises
an error naming both. Choose it before the first graph-lite call.

## Run the tests

```bash
tests/graph-lite/bindings/run.sh                 # abi + all four bindings
tests/graph-lite/bindings/run.sh abi             # the ABI coverage guard alone
tests/graph-lite/bindings/run.sh python ruby     # a subset
```

or one binding directly:

```bash
(cd bindings/python && python3 -m unittest discover -s tests)
(cd bindings/ruby && ruby -Ilib -e 'Dir["test/*_test.rb"].sort.each { |file| require_relative file }')
(cd bindings/javascript && bun test)
(cd bindings/rust && LD_LIBRARY_PATH="$(dirname "$GRAPH_LITE_LIBRARY")" cargo test --workspace)
```

`run.sh` fails when `GRAPH_LITE_LIBRARY` is unset or a suite's toolchain is
missing — it never skips. On this shared machine wrap it: `heavy tests/graph-lite/bindings/run.sh`.

## Layout of a binding

Every binding has the same two layers:

| Layer         | Python               | Ruby                    | JavaScript   | Rust                        |
| ------------- | -------------------- | ----------------------- | ------------ | --------------------------- |
| ABI table     | `graph_lite/_abi.py` | `lib/graph_lite/abi.rb` | `src/abi.ts` | `graph-lite-sys/src/lib.rs` |
| Idiomatic API | `graph_lite/*.py`    | `lib/graph_lite/*.rb`   | `src/*.ts`   | `graph-lite/src/*.rs`       |

The ABI table is the only place a C signature is written down. The three
table-driven ones spell widths with the same tokens (`PTR`, `STR`, `I32`,
`U16`, `U32`, `U64`, `I64`, `F64`, `USIZE`, `VOID`), and integer arguments are
range-checked at that one seam, so a wrapper method cannot forget to.

## When `graph-lite.h` changes

`tests/graph-lite/bindings/abi_coverage.test.ts` parses the header and fails
when any binding is missing an entry point, binds one with a different
parameter count or width, never calls one from its wrapper, or still binds one
that is gone. To add an entry point:

1. declare it in each binding's ABI table;
2. wrap it in the idiomatic layer and cover it in that binding's test;
3. run `tests/graph-lite/bindings/run.sh`.

## Handle lifetime

A wrapper is the only owner of its C handle and releases it exactly once: on
explicit close, at the end of a scope (`with`, `open { }`, `using`, `Drop`), or
when the collector finalizes an abandoned object. No public constructor adopts
a pointer, and a Ruby handle cannot be `dup`ed or `clone`d. After close, a call
raises the binding's closed-handle error without reaching the library — the C
ABI assigns no status code to a stale pointer, so the bindings never pass one.
In Python and Ruby a close from one thread waits for calls in flight on
another before the native release runs.

## Not here

- **Go (cgo)** — no Go toolchain was available to test it, and an untested
  binding is worse than none.
- **Node.js** — the JavaScript binding uses `bun:ffi`. A Node port would sit on
  a third-party FFI package (koffi) and needs its own tested ABI table.
- **Registry packages** — nothing is published to PyPI, RubyGems, npm or
  crates.io yet; the manifests are in place.
