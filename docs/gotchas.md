# Gotchas — symptom → cause → fix

A **diagnostic runbook**, read when something is already wrong. Preventive rules —
the ones that bite before any symptom — live in [`../CLAUDE.md`](../CLAUDE.md);
the split matters, or `CLAUDE.md` bloats into this file.

Add an entry the first time a symptom costs someone real time. Date it. Delete it
when it stops being true.

---

### `cmake --preset dev` fails with "Invalid extra field ... in Preset"

**Cause:** a field CMake's preset schema does not accept for that version —
`sourceDir` on a configure preset, for example, is not valid.
**Fix:** a separate source root needs its own `CMakePresets.json` (as
`graph-lite/` has), or an explicit `cmake -S <dir> -B <dir>` invocation. Check
your CMake version against `"version"` at the top of the presets file.
_(2026-08)_

---

### `ctest` reports "No tests were found"

**Cause:** the binary was never built, or a suite was registered with a bare
`add_test` instead of `ulsp_add_test`, so `gtest_discover_tests` never ran.
**Fix:** `bin/dev test` builds first, then runs. `bin/dev doctor` reports the
discovered test count as a row. Register suites with the helper.
_(2026-08)_

---

### clangd shows "file not found" for a header that plainly exists

**Cause:** `.clangd` points clangd at `build/dev/compile_commands.json`, and that
file is absent (a fresh checkout or worktree) or older than the CMake files.
**Fix:** `bin/setup`, or `cmake --preset dev` when only stale. `bin/dev doctor`
has a row for both cases.
_(2026-12)_

---

### A guard fails on a word inside a longer identifier — or fails to

**Cause:** `scripts/lint/graph-lite-vocabulary.ts` tokenises camelCase and
snake_case before matching, because `\bsymbol\b` does not match `SymbolNode` and
that is exactly the shape a leak takes. Consequence: `SymbolNode` is flagged,
`symbolic` is not.
**Fix:** rename to the generic equivalent. Do not add an allowlist entry — the
translation belongs in `analysis/`.
_(2026-08)_

---

### CI is green locally but red on a workflow change (or vice versa)

**Cause:** the gate is defined once in `scripts/lib/gate.ts`; CI runs the same
command strings. `scripts/ci-parity.test.ts` fails when they diverge.
**Fix:** change `gate.ts` and `ci.yml` in the same commit, then
`bun test scripts/`.
_(2026-08)_

---

### Every CI job sits queued forever with no logs and no runner

**Cause:** a runner label the repo is not enrolled for. An un-enrolled label does
not fail — no runner is ever assigned, so the required check is **absent** rather
than red, and nothing can merge on any branch.
**Fix:** `runs-on: ubuntu-latest`, which is what `ci-parity.test.ts` pins. Moving
off it means enrolling the repo and updating that assertion in the same commit.
_(2026-08)_

---

### The format gate passes locally and fails in CI on the same files

**Cause (fixed 2026-08):** `scripts/format.ts` listed files with `git ls-files`, so
in a tree where nothing was staged it found zero files, said "no C/C++ sources
tracked yet", and exited 0. A gate that answers with silence instead of an error.
It now globs the filesystem, and zero matches is a **failure**, not a pass.
**Also check:** your `clang-format` major version. The repo pins 18; the script
refuses any other, because output differs between majors and an unpinned
formatter makes "formatted" mean two different things.
_(2026-08)_

---

### CI skipped the build and reported green

**Cause (fixed 2026-08):** the change detector returned an empty list when the
base ref did not resolve — a first push sends an all-zero `before` ref — and
downstream read empty as "nothing changed". Under-detection is the dangerous
direction: nothing errors.
**Fix:** `changedFiles()` returns `UNKNOWN_BASE`, and `computeAffected` treats it
as a full-gate path. Pinned by `scripts/lib/affected.test.ts`.
_(2026-08)_

---

### The published Linux binary aborts on an exception that a `catch` is waiting for

`terminate called after throwing an instance of …`, while the same steps on a local
build print an error and go on.

**Cause:** the exception crosses a C frame. `std::call_once` runs its function under
`pthread_once`; the release binary is static musl, whose `pthread_once` has no unwind
tables, so the unwinder stops there and calls `std::terminate`. glibc has the tables:
no local build and no CI suite shows it. 0.4.1 and before lost the whole daemon to one
undecodable cache entry this way.
**Fix:** `core::Once` (`engine/include/engine/core/once.hpp`); `scripts/lint/no-call-once.ts`
bans the other. For any other C function that calls back into C++, catch inside the
callback. To see the stack: `bun run scripts/symbolize.ts <crash file>`
([crash-reports.md](engine/crash-reports.md)).
_(2026-12)_

---

### On macOS a request waits a minute for a small repository, or a daemon test times out

"the workspace … is still loading" for 90 s on 1500 files, and the daemon suites ran 5 to 90
times as long as on Linux while the pure-CPU suites kept pace. Red now and then, by what else
ran on the machine.

**Cause:** background threads ran under `PRIO_DARWIN_BG`. That is not "nice": while any other
program does disk I/O the kernel lets such a thread start one read per 85 ms (xnu
`LOWPRI_TIER2_IO_PERIOD_MSECS`; 15 ms on an SSD). A demand index reads on those threads.
**Fix:** `lower_this_thread` in `engine/src/core/thread_pool.cpp` takes the lowest place in the
default QoS class, which is lower CPU priority and unthrottled I/O; `pool_test.cpp` holds it on
macOS. The launchd plist said the same twice (`ProcessType Background`, `LowPriorityIO`) and no
longer does.
_(2026-12)_

---

### Only Windows stops a test: `cannot compare incompatible span iterators for equality`

**Cause:** what was found in one range was compared with the end of another,
`std::ranges::find(all.subspan(1), x) != all.end()`. Undefined, and right by luck in libstdc++
and libc++, where the iterator of a span is as good as a pointer: no sanitizer sees it. In a
debug build the MSVC STL's iterator knows its range. The same of a `string_view`, and of a
`vector`, which `_GLIBCXX_DEBUG` checks on Linux too.
**Fix:** name the part once and ask that for both. `scripts/lint/iterator-ranges.ts` finds the
shape on every system, in one expression or through an `auto`; not an iterator that a function
hands on.
_(2026-12)_

---

### Only Windows fails now and then with `cannot replace`: Access is denied

**Cause:** Windows refuses to rename a file, or to replace one, while anybody has it open: a
reader of ours, `ulsp doctor`, a virus scanner that looks at what was just written. It lasts for
milliseconds, so a test fails once in a few hundred runs and passes alone.
**Fix:** `core::move_file`, or `core::when_free` around another call that replaces
(`engine/include/engine/core/move_file.hpp`): both try again for a second.
`scripts/lint/file-moves.ts` bans a bare rename.

A test that writes over such a file with an `std::ofstream` is refused without a word, goes on with
the old bytes, and fails as if ulsp were wrong: a damaged cache that was "used". Write with
`test::spit` (`tests/engine/core/spit.hpp`), which waits as well and then says what it could not write.
_(2026-12)_

### Only Windows fails to link a test: `/failifmismatch: mismatch detected for '_ITERATOR_DEBUG_LEVEL'`

**Cause:** the objects of one program were compiled for two ABIs of the standard library.
graph-lite's allocation suites take the release one in a debug build, and something they link did
not. No other STL has the two, so Linux and macOS link it.
**Fix:** say the ABI where the library is made, `ulsp_stl_abi(<target> <abi>)`
(`tests/CMakeLists.txt`): CMake then refuses the mix on every system, as `ULSP_STL_ABI`.
`ulsp_test_objects()` makes what every suite links once for each ABI, and
`scripts/lint/stl-abi.ts` bans the macros anywhere else.
_(2026-12)_

---

### `ulsp.socket` is failed (`service-start-limit-hit`), or a new session hangs once it is enabled

**Cause:** systemd gives up a unit that starts more than five times in ten seconds, and its socket. Up to
1.2 one session of another ulsp version was enough: each daemon exited to make way for that version,
and systemd started the same one again. The hang is a plain daemon that was running already: it kept
the instance lock, and what systemd started exited at once, every two seconds.
**Fix:** update ulsp ([no restart loop](engine/daemon.md#running-as-a-service) since), then
`systemctl --user reset-failed ulsp.service ulsp.socket && systemctl --user start ulsp.socket`. A
session that says `no daemon of version … one of version … answers` is a second installation: bring both
to one version.
_(2026-12)_

---

### After an upgrade, or `systemctl --user restart ulsp.service`, an agent has lost its ulsp tools

**Cause:** the session was begun by ulsp 1.2 or before, whose shim ends with its daemon. The shim is a
process of the version it was started with, whatever is installed since.
**Fix:** reconnect it once (`/mcp` in Claude Code). A session begun by a later version
[outlives its daemon](engine/daemon.md#a-session-outlives-its-daemon). When one of those ends too, its
stderr says why: `ulsp daemon stop` ends sessions on purpose; else no daemon took it within 40 s, and
`ulsp report` has what became of the last.
_(2026-12)_

---

### callgrind says that a change made one project dearer and the next one much cheaper

**Cause:** a file gets 2 s of processor time (`kNamesTime`), and under callgrind everything takes tens of
times as long. On a slow runner some parses reach the limit and are cut. A cut parse costs less, and teaches
nothing, so the same text is parsed again for the next question: the count goes either way, by the machine.
Of two runs of okhttp, 9 of 58 parses of one kind of question were cut in the second (+13 %), and 9 of 13 of
another (-25 %), and neither was the change.
**Fix:** compare no row in which a parse was cut. Each has a `ts_parser_parse` and no `ts_tree_delete`: the
command is in `tests/engine/mcp/replay_bench.cpp`. The inclusive cost of a function that parses nothing can
be compared all the same.
_(2026-12)_

---

### The published Linux binary ends on nested input that every test takes

**Cause:** a walk that recurses, on a stack smaller than that of the tests. The binary links musl, whose
threads had 128 KiB up to 1.5.2 (`/proc/<pid>/maps` of a daemon); those of glibc, which the tests run
on, have 8 MiB. Found when a list in a list, 1,000 deep, ended `init` of a build before 1.6.
**Fix:** `-z stack-size` in `cmake/ReleaseStatic.cmake`, checked by `scripts/release/package.ts`. A walk
that goes as deep as its input is long still has to be a loop. `std::regex` is one before GCC 16: ask a
file's text through `parse::TextRegex`. A `g++` of 16 on your machine does not show it, CI's 13 does.
_(2026-12)_

---

### The published Linux binary is slower than the last one, and no build here is

**Cause:** something copied by a size, or over a distance, that is no multiple of 8. musl's `memmove` and
`memcpy` go byte by byte then, where glibc's take 32 at a time. One more bit in tree-sitter's `QueryState`
made it 20 bytes from 16: `init` of Elixir's source took 42% more CPU time in the binary of 1.7's first
rehearsal, and 2% more in each build with glibc.
**Fix:** the rehearsal counts it, by language and beside the last release (`scripts/perf/release-cost.ts`, its job
`cost`). Where one is dearer, `valgrind --tool=callgrind` of both, with `ulsp.debug` of their debug archives
beside them, and look at `memmove` first. What only a large project shows: `init` of a few by turns with the last
release.
_(2026-12)_

---

### A patch of a vendored file is in the tree, and the binary does what it did before

**Cause:** The patched copy only stands in front of the original, under the same name: `lib.c` and its
command are the same, and it finds another `./subtree.c` than before. ninja and ccache know the files
that were read, and not those that were looked for and missing, so both keep the old object. A build
of CI with a warm cache does too, and every suite is green. The fix of a race in tree-sitter was in no
binary that way, until ThreadSanitizer named the line of the original.
**Fix:** Give the copy a name of its own, and have the file that includes it say that
(`cmake/patches/tree-sitter-ref-count.cmake`). What an object was made of:
`readelf --debug-dump=decodedline <object> | grep -oE '[^ ]*/subtree\.c' | sort -u`.
_(2026-12)_

### `init` of one repository ends in a segmentation fault in `ts_node_named_child`

**Cause:** Tree-sitter reads through a null node: `ts_node_named_child`, `ts_node_child_by_field_name`,
`ts_node_type` and most others take the tree out of it unasked. A field is null where the grammar
says it is optional and the code has none: the type of `...args` in `(...args) => {}`.
**Fix:** Put the question into the helper that every reader of the file goes through (`field`,
`first_child` in `extract/typescript_signatures.cpp`; `field`, `rule`, `text`, `type_of` in Tier 3),
not at each caller. `parse::named_children` and `parse::node_text` ask already. A new form that is
read for TypeScript goes into the sample of `half_typed_script_test.cpp`, which is extracted cut off
at every byte and without each of its words.
_(2026-12)_

---

### A small file takes ten seconds and has no symbols, or ends the process

**Cause:** tree-sitter's error recovery. It can begin again and again at one place of the text with a
version that is no further than the last one, until the limit on a file's time ends it:
`const c = { t: r ho = { t: p ]` did, in any TypeScript file. And what its stack calls itself for once a
level ends a thread. Both are patched (`cmake/patches/tree-sitter-recovery.cmake`).
**Fix:** read what the parser does, without a build: npm's `web-tree-sitter` of the version that is pinned
here is the same runtime, `tree-sitter-wasms` has the grammars, and `parser.setLogger` names each step. The
same lines over and over are a loop, and a `progressCallback` that returns true ends it. Take words away
while it still loops: what is left is the test.
_(2027-01)_
