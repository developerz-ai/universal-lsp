---

name: build-and-test
description: 'Build, test and debug this C++ project: presets, sanitizers, clang-tidy, a failed compile, link or test, a segfault.'
allowed-tools: Bash, Read, Edit
---

# Build and test

As a workstream of `/large-work` you run of this only what needs no build: [the coordinator does the rest](../../../docs/standards/large-work.md#who-builds-the-coordinator-in-a-queue).
The everyday commands are in `CLAUDE.md`, "The loop". These are the others:

| Question                                                   | Command                                               |
| ---------------------------------------------------------- | ----------------------------------------------------- |
| what failed last time                                      | `bin/dev test --rerun-failed` (`asan`, `tsan` too)    |
| build only · does it compile, without a build              | `bin/dev build [preset]` · `bin/dev parse [files]`    |
| one binary of the dev tree, with arguments                 | `bin/dev run <target> [args]`                         |
| memory bugs · data races (not in the gate)                 | `bin/dev asan [regex]` · `bin/dev tsan [regex]`       |
| the expected output changed on purpose                     | `bin/dev golden [regex]`, then read the diff          |
| static analysis (`--enforced`: only what fails CI)         | `bin/dev tidy [--files <paths>]`, those with no build |
| where does a slow `ulsp` command spend its time?           | `bin/dev profile <ulsp args>`                         |
| which compiles are slow? which headers? (clang)            | `bin/dev build-times [N \| --trace]`                  |
| start a build tree over; what holds the disk?              | `bin/dev clean [preset]`, `bin/dev disk`              |
| environment wrong? stale worktrees or branches? loop slow? | `bin/dev doctor [--fix] [--timings]`                  |

What each tier runs and costs, the presets, how builds share a machine and a cache:
[`docs/standards/dev-loop.md`](../../../docs/standards/dev-loop.md). Debug info has paths relative to the checkout: run
gdb from its root.

## Failure → fix

| Symptom                            | Do                                                                                                    |
| ---------------------------------- | ----------------------------------------------------------------------------------------------------- |
| `No tests were found`              | build first (`bin/dev test` does), and register via `ulsp_add_test`, not bare `add_test`              |
| `no test in tests/ matches`        | a name is `<target>.<Suite>.<Test>`; the target is in the `CMakeLists.txt` beside the source          |
| clangd cannot find a header        | `bin/dev doctor --fix`                                                                                |
| `PCH file uses a newer PCH format` | clang-tidy was run by hand on the compile database: `bin/dev tidy` leaves the precompiled headers out |
| ASan reports a use-after-free      | read the allocation trace, not just the free: arena and pmr lifetimes are the usual cause             |
| `over the CPU budget`, high load   | the machine, not the test: `bin/dev remote`. The limit does not move                                  |
| green here, red in CI              | `bin/pr ci <N>`, then `/fix-ci`                                                                       |

## Adding a suite

`ulsp_add_test(<subsystem>_<what>_test SOURCES … LINK …)`, in the `CMakeLists.txt` beside its sources:
[`docs/standards/testing.md`](../../../docs/standards/testing.md#registering-a-suite).
