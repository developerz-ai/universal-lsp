---

name: build-and-test
description: Build, run and debug this C++ project — CMake presets, CTest, sanitizers, clang-tidy, and which gate tier to run. Triggers: build, compile, test, ctest, cmake, sanitizer, asan, segfault, linker error.
allowed-tools: [Bash, Read, Edit]
---

# Build and test

## Which command

| Question                                                   | Command                              |
| ---------------------------------------------------------- | ------------------------------------ |
| did my edit format + pass the guards?                      | `bin/check --files <paths>`          |
| do the subsystems I touched still pass?                    | `bin/check --changed`                |
| is the repo green? (once, before push)                     | `bin/check`                          |
| build only                                                 | `bin/dev build [preset]`             |
| one test                                                   | `bin/dev test <regex>`               |
| memory bugs                                                | `bin/dev asan`                       |
| data races (not in the gate)                               | `bin/dev tsan [regex]`               |
| graph-lite benchmark numbers                               | `bin/dev bench`                      |
| which compiles are slow?                                   | `bin/dev build-times [N]`            |
| which headers cost the most? (clang)                       | `bin/dev build-times --trace`        |
| start a build tree over                                    | `bin/dev clean [preset\|--all]`      |
| environment wrong? stale worktrees or branches? loop slow? | `bin/dev doctor [--fix] [--timings]` |

Presets: `dev` (the gate) · `dev-lite` (`-Og -g1`, for a box under 16 GB RAM) ·
`asan` · `tsan` · `fuzz` (clang + libFuzzer; targets `fuzz_*` in `tests/engine/fuzz`, `tests/analysis`) ·
`trace` (clang `-ftime-trace`) · `bench` (Release + frame pointers, builds
`graph_lite_bench`) · `release`. ccache and mold/lld are used automatically when
installed; the cache is shared across checkouts and worktrees, so paths in debug
info are repo-relative — run gdb from the repo root.

Budgets: `--files` ≤ 3 s · `--changed` ≤ 30 s · full gate ≤ 3 min · edit one
`.cpp` → its suite ≤ 5 s. Over budget is a bug. Table: `docs/standards/dev-loop.md`.

Never hand-roll a `cmake` invocation a preset covers. Never trust a piped exit
code — `cmd \| tail; echo $?` reports `tail`'s status.

## Failure → fix

| Symptom                           | Do                                                                                                          |
| --------------------------------- | ----------------------------------------------------------------------------------------------------------- |
| `No tests were found`             | build first (`bin/dev test` does), and register via `ulsp_add_test`, not bare `add_test`                    |
| clangd cannot find a header       | `.clangd` reads `build/dev/compile_commands.json`: `bin/setup` (absent) or `cmake --preset dev` (stale)     |
| a warning fails the build         | fix the code. `-Werror` is deliberate; **never** add a suppression                                          |
| ASan reports a use-after-free     | read the allocation trace, not just the free — arena/pmr lifetimes are the usual cause                      |
| `clang-format` is the wrong major | install `clang-format-18`; the gate finds it by name, no `CLANG_FORMAT` needed                              |
| a guard fires                     | the message names the fix. Never an allowlist entry                                                         |
| green locally, red in CI          | the parity bug: fix `scripts/lib/gate.ts` and `.github/workflows/ci.yml` together, then `bun test scripts/` |

## Adding a suite

```cmake
ulsp_add_test(engine_offsets_test
    SOURCES offsets_test.cpp
    LINK    ulsp::engine)
```

Name it `<subsystem>_*` — `scripts/lib/affected.ts` maps subsystem to CTest regex
by prefix, so a differently-named suite silently stops being selected by the
scoped tier.

Details: `docs/standards/testing.md`, `docs/standards/dev-loop.md`.
