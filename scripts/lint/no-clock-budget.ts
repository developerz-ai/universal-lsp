/**
 * A test does not judge the code by a clock (docs/standards/testing.md, "Count the work").
 * How long something took says who else was using the machine: under load such a test fails
 * for nothing, and people learn to run it again. Processor time is no way out, a busy machine
 * takes the caches too: ratios of it that are 8 alone read 23 and 29 beside a build.
 *
 * What to compare instead: the steps the code takes (tests/support/steps.hpp), how often a
 * thread had to wait (tests/support/waits.hpp), what it reads or allocates
 * (tests/analysis/tree_reads.cpp, allocations.cpp); or hold the work that must not be waited
 * for (tests/engine/core/gate.hpp).
 *
 * SCANNED: C/C++ under tests/, comments stripped; not the benches, `*_bench.cpp`, which no
 * suite runs and whose job is to measure.
 * ALLOWED: ALLOWLIST pins each file that reads a clock, how often, and what for.
 */
import { Glob } from 'bun';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { stripComments } from './no-subprocess.ts';

/** Until when a test waits for what may never come: a hang, not a budget. */
const HANG = 'gives up on what never comes';

/** Repo-relative files that may read a clock: how many times, and what for. */
export const ALLOWLIST: Record<string, { reads: number; reason: string }> = {
  'tests/analysis/hostile_text.hpp': {
    reads: 2,
    reason: 'tree-sitter takes minutes on some inputs; a stop is honoured within 10 s of CPU',
  },
  'tests/analysis/routes_budget_test.cpp': { reads: 1, reason: 'getrusage: memory, not time' },
  'tests/analysis/time_limit_test.cpp': {
    reads: 1,
    reason: 'the limit is on processor time: a thread uses some up',
  },
  'tests/engine/cli/serve_smoke_test.cpp': {
    reads: 8,
    reason: `${HANG}; and dz contract #10, a handshake within 1 s: the best of three took 25-118 ms`,
  },
  'tests/engine/daemon/daemon_process_test.cpp': {
    reads: 2,
    reason: 'whether an answer ran into its own deadline, and has to be asked for again',
  },
  'tests/engine/daemon/index_slots_test.cpp': { reads: 2, reason: 'a deadline is the argument' },
  'tests/engine/daemon/local_stream_test.cpp': { reads: 2, reason: HANG },
  'tests/engine/daemon/process.hpp': { reads: 5, reason: HANG },
  'tests/engine/daemon/process_win.hpp': { reads: 1, reason: HANG },
  'tests/engine/daemon/registry_test.cpp': { reads: 2, reason: 'recorded, never compared' },
  'tests/engine/daemon/repo_fixture.hpp': { reads: 2, reason: HANG },
  'tests/engine/daemon/server_test.cpp': { reads: 2, reason: HANG },
  'tests/engine/daemon/stale_answers_test.cpp': { reads: 2, reason: HANG },
  'tests/engine/deps_smoke_test.cpp': { reads: 1, reason: 'a timer that is due at once' },
  'tests/engine/edit/staging_test.cpp': { reads: 2, reason: 'getrusage: memory, not time' },
  'tests/engine/lsp/lsp_latency_test.cpp': {
    reads: 2,
    reason: 'CPU of one hover: 0.3 ms against 30',
  },
  'tests/engine/lsp/lsp_offload_test.cpp': {
    reads: 2,
    reason: 'whether an answer ran into its own deadline, and has to be asked for again',
  },
  'tests/engine/workspace/inotify_test.cpp': { reads: 2, reason: 'printed, never compared' },
  'tests/engine/workspace/walker_perf_test.cpp': { reads: 2, reason: 'printed, never compared' },
  'tests/graph-lite/concurrency_test.cpp': { reads: 2, reason: HANG },
  'tests/support/test_record.cpp': {
    reads: 3,
    reason: 'what each test cost, for its budget and for who runs beside whom (scripts/ctest.ts)',
  },
  'tests/support/waits.cpp': { reads: 1, reason: 'getrusage: waits, not time' },
};

const CLOCKS =
  /\b(?:(?:steady_clock|high_resolution_clock)::now|thread_cpu_time|getrusage|clock_gettime|GetProcessTimes|GetThreadTimes|QueryPerformanceCounter|std::clock)\s*\(/g;

export const name = 'no-clock-budget';
export const describe = 'tests/ judge the code by what it does, not by a clock';

export async function run(
  root: string = REPO_ROOT,
  allowlist: typeof ALLOWLIST = ALLOWLIST,
): Promise<Finding[]> {
  const findings: Finding[] = [];
  const seen = new Set<string>();
  for await (const rel of new Glob('tests/**/*.{c,cc,cpp,h,hpp}').scan({ cwd: root })) {
    if (rel.endsWith('_bench.cpp')) continue;
    const text = stripComments(await Bun.file(`${root}/${rel}`).text()).join('\n');
    const reads = [...text.matchAll(CLOCKS)];
    if (reads.length > 0) seen.add(rel);
    const allowed = allowlist[rel]?.reads ?? 0;
    if (reads.length === allowed) continue;
    const at = reads.at(-1)?.index ?? 0;
    findings.push({
      file: rel,
      line: text.slice(0, at).split('\n').length,
      message:
        `reads a clock ${reads.length} times, scripts/lint/no-clock-budget.ts allows ${allowed}. ` +
        'A time says how busy the machine was: count steps (tests/support/steps.hpp) or waits ' +
        '(tests/support/waits.hpp), or hold the work that must not be waited for ' +
        '(tests/engine/core/gate.hpp). To give up on a hang, or only to print: pin it there, ' +
        'with the reason',
    });
  }
  for (const rel of Object.keys(allowlist)) {
    if (seen.has(rel)) continue;
    findings.push({
      file: 'scripts/lint/no-clock-budget.ts',
      line: 1,
      message: `ALLOWLIST names ${rel}, which reads no clock: remove the entry`,
    });
  }
  return findings;
}
