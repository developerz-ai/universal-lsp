---

name: build-and-test
description: 'Build, run and debug this C++ project — CMake presets, CTest, sanitizers, clang-tidy, and which gate tier to run. Triggers: build, compile, test, ctest, cmake, sanitizer, asan, segfault, linker error.'
allowed-tools: Bash, Read, Edit
---

# Build and test

## Which command

| Question                                                   | Command                                  |
| ---------------------------------------------------------- | ---------------------------------------- |
| did my edit format + pass the guards?                      | `bin/check --files <paths>`              |
| may I push?                                                | `bin/check --changed`                    |
| is the repo green?                                         | the PR's CI; here `heavy bin/check`      |
| build only                                                 | `bin/dev build [preset]`                 |
| one test, or one suite                                     | `bin/dev test <regex>`                   |
| what failed last time                                      | `bin/dev test --rerun-failed`            |
| memory bugs                                                | `bin/dev asan [regex]`                   |
| data races (not in the gate)                               | `bin/dev tsan [regex]`                   |
| static analysis of my change                               | `bin/dev tidy`                           |
| graph-lite benchmark numbers                               | `bin/dev bench`                          |
| where does a slow `ulsp` command spend its time?           | `bin/dev profile <ulsp args>`            |
| which compiles are slow? which headers? (clang)            | `bin/dev build-times [N \| --trace]`     |
| start a build tree over; what holds the disk?              | `bin/dev clean [preset]`, `bin/dev disk` |
| environment wrong? stale worktrees or branches? loop slow? | `bin/dev doctor [--fix] [--timings]`     |

What each tier runs and costs, the presets, how builds share a machine and a cache:
[`docs/standards/dev-loop.md`](../../../docs/standards/dev-loop.md). Debug info has paths relative to
the checkout: run gdb from its root.

Never hand-roll a `cmake` invocation a preset covers. Never trust a piped exit
code — `cmd \| tail; echo $?` reports `tail`'s status.

## Failure → fix

| Symptom                           | Do                                                                                                      |
| --------------------------------- | ------------------------------------------------------------------------------------------------------- |
| `No tests were found`             | build first (`bin/dev test` does), and register via `ulsp_add_test`, not bare `add_test`                |
| clangd cannot find a header       | `.clangd` reads `build/dev/compile_commands.json`: `bin/setup` (absent) or `cmake --preset dev` (stale) |
| a warning fails the build         | fix the code. `-Werror` is deliberate; **never** add a suppression                                      |
| ASan reports a use-after-free     | read the allocation trace, not just the free — arena/pmr lifetimes are the usual cause                  |
| `clang-format` is the wrong major | install `clang-format-18`; the gate finds it by name, no `CLANG_FORMAT` needed                          |
| a guard fires                     | the message names the fix. Never an allowlist entry                                                     |
| green here, red in CI             | `bin/pr ci <N>`, then `/fix-ci`                                                                         |

## Adding a suite

`ulsp_add_test(<subsystem>_<what>_test SOURCES … LINK …)`, in the `CMakeLists.txt` beside its sources:
[`docs/standards/testing.md`](../../../docs/standards/testing.md#registering-a-suite).
