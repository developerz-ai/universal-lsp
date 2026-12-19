import { describe, expect, it } from 'bun:test';

import {
  bunTest,
  cleanLog,
  compiler,
  ctest,
  digest,
  fallback,
  gate,
  perfGate,
} from './ci-digest.ts';
import { REPO_ROOT } from './git.ts';

/** A real `gh run view --log-failed` capture, cut to the part that matters. */
const capture = async (name: string) =>
  Bun.file(`${REPO_ROOT}/scripts/fixtures/ci-logs/${name}.log`).text();
const lines = async (name: string) => cleanLog(await capture(name));

describe('cleanLog', () => {
  it('drops the job, step and timestamp prefix, a BOM and color codes', () => {
    const raw =
      'CI\tGate\t﻿2026-12-18T23:44:08.6954885Z ##[group]Run x\n' +
      'CI\tUNKNOWN STEP\t+ [\n' +
      'CI\tGate\t2026-12-18T23:44:08.6955360Z \x1b[36;1mscope=()\x1b[0m\r';
    expect(cleanLog(raw)).toEqual(['##[group]Run x', '+ [', 'scope=()']);
  });
});

describe('ctest', () => {
  it('keeps the failed test, its gtest block with the daemon.log section, and the summary', async () => {
    const found = ctest(await lines('ctest-macos')).lines;
    expect(found[0]).toContain('Test  #563: engine_daemon_process_test');
    expect(found[0]).toContain('***Failed');
    expect(found).toContain(
      '  [ RUN      ] DaemonProcessTest.AnAbruptExitMidIndexLeavesACacheTheNextDaemonUses',
    );
    expect(found).toContain('  tests/engine/daemon/process.hpp:308: Failure');
    expect(found).toContain('  --- daemon.log ---');
    expect(found).toContain('  --- end daemon.log ---');
    expect(found).toContain('99% tests passed, 1 tests failed out of 4126');
    expect(found.at(-1)).toContain('563 - engine_daemon_process_test');
    // A skipped test is not a failure, and a passing one prints nothing.
    expect(found.join('\n')).not.toContain('Skipped');
    expect(found.join('\n')).not.toContain('UniqueFdSaysWhetherTheCloseFailed');
  });

  it('caps a long failure but keeps the end of a diagnostic section', () => {
    const block = [
      '[ RUN      ] S.T',
      ...Array.from({ length: 100 }, (_, i) => `failure ${i}`),
      '--- why_alive ---',
      ...Array.from({ length: 100 }, (_, i) => `alive ${i}`),
      '--- end why_alive ---',
      '[  FAILED  ] S.T (5 ms)',
    ];
    const found = ctest(block).lines;
    expect(found.length).toBeLessThan(70);
    expect(found).toContain('  … 76 more line(s)');
    expect(found).toContain('  alive 99');
    expect(found).toContain('  --- end why_alive ---');
    expect(found.at(-1)).toBe('  [  FAILED  ] S.T (5 ms)');
  });

  it('ignores a summary with no failed test, so the fallback shows the real error', () => {
    const log = ['100% tests passed, 0 tests failed out of 12', 'boom', '##[error]exit 1'];
    expect(ctest(log).lines).toEqual([]);
    expect(digest(log.join('\n')).lines.slice(0, 3)).toEqual([
      '── last lines before the error',
      '100% tests passed, 0 tests failed out of 12',
      'boom',
    ]);
  });

  it('says so when a test never printed its end', () => {
    const found = ctest(['[ RUN      ] S.T', 'boom', '  Start  12: next.Test']).lines;
    expect(found).toEqual([
      '  [ RUN      ] S.T',
      '  boom',
      '  (the test printed no end: it crashed or was killed)',
    ]);
  });
});

describe('bunTest', () => {
  it('keeps each (fail) once, with the error and diff bun printed above it', async () => {
    const found = bunTest(await lines('bun-test')).lines;
    expect(found[0]).toBe(
      '(fail) reads the names of every parameterised suite in this repository [31.44ms]',
    );
    expect(found).toContain('  error: expect(received).toEqual(expected)');
    expect(found).toContain('  +   "tests/analysis/robustness_test.cpp",');
    expect(found.filter((line) => line.startsWith('(fail)'))).toHaveLength(1);
    expect(found.join('\n')).not.toContain('##[error]');
    expect(found.at(-1)).toBe('1 fail');
  });
});

describe('gate', () => {
  it('keeps the ✖ steps and the indented command under one', async () => {
    expect(gate(await lines('clang-tidy')).lines).toEqual([
      '✖  analysis/src/extract/lexical_hints.cpp 11.1s',
      '✖  clang-tidy failed on 1 of 63 file(s) 243.9s',
      '  clang-tidy-18 -p build/dev analysis/src/extract/lexical_hints.cpp',
    ]);
  });
});

describe('compiler', () => {
  it('keeps a clang-tidy error with its check name, not its warnings or notes', async () => {
    const found = compiler(await lines('clang-tidy')).lines;
    expect(found).toHaveLength(1);
    expect(found[0]).toStartWith('analysis/src/extract/lexical_hints.cpp:141:56: error: ');
    expect(found[0]).toContain('[bugprone-im');
  });

  it('keeps the failed object and the compiler error, without the runner path', async () => {
    expect(compiler(await lines('compiler')).lines).toEqual([
      'FAILED: [code=1] tests/engine/lsp/CMakeFiles/engine_lsp_semantic_tokens_test.dir/lsp_semantic_tokens_test.cpp.o',
      "tests/engine/lsp/lsp_semantic_tokens_test.cpp:70:76: error: missing field 'plugin_spec' initializer [-Werror,-Wmissing-designated-field-initializers]",
    ]);
  });

  it('prints 30 of 31 errors once, then how many it left out', () => {
    const log = Array.from({ length: 31 }, (_, i) => `a.cpp:${i + 1}:1: error: e${i}`);
    const found = compiler(log).lines;
    expect(found).toHaveLength(31);
    expect(found.at(-1)).toBe('… 1 more line(s)');
    expect(new Set(found).size).toBe(found.length);
  });

  it('keeps a biome error and its file, not its warnings', async () => {
    expect(compiler(await lines('biome')).lines).toEqual([
      'docs/engine/performance.md format: × Formatter would have printed the following content:',
    ]);
  });
});

describe('perfGate', () => {
  it('keeps the micro rows past tolerance, the explanation, and saves the re-pin block', async () => {
    const found = perfGate(await lines('micro-gate'));
    expect(found.lines).toEqual([
      '### perf: micro',
      '| metric | baseline | measured | delta | tolerance | verdict |',
      '| types_python.instructions | 45665169 | 32983569 | -27.8% | ±3% | improved (re-pin) |',
      '| types_python.allocs | 89023 | 13524 | -84.8% | ±2% | improved (re-pin) |',
      '| types_python.alloc_bytes | 2422106 | 2272073 | -6.2% | ±2% | improved (re-pin) |',
      expect.stringMatching(/^micro gate: a deterministic count moved past its tolerance/),
    ]);
    expect(found.saved).toHaveLength(1);
    expect(found.saved?.[0]?.target).toBe('bench/baselines/micro.json');
    const pinned = JSON.parse(found.saved?.[0]?.content as string);
    expect(pinned.metrics['types_python.allocs'].value).toBe(13524);
  });

  it('keeps the bench rows that are not ok, a regression among them, per corpus', async () => {
    const found = perfGate(await lines('perf-gate'));
    expect(found.lines).toContain('| settle_p50_ms | 4.09 | 6.25 | +52.8% | ±50% | regressed |');
    expect(found.lines).toContain('### perf: django');
    expect(found.lines.join('\n')).not.toContain('| cache_mb ');
    expect(found.lines.join('\n')).not.toContain('##[error]');
    expect(found.lines).toContain(
      '| warm_search_rss_mb | 77.4 | 61.1 | -21.1% | ±15% | improved (re-pin) |',
    );
    expect(found.saved).toEqual([]);
  });

  it('takes a re-pin target only when it is a plain bench/baselines/ path', () => {
    const block = (target: string) => [
      '| metric | baseline | measured | delta | tolerance | verdict |',
      '| a | 1 | 2 | +100% | ±1% | improved (re-pin) |',
      `micro gate: moved against ${target}. Re-pin:`,
      '{',
      '  "metrics": {}',
      '}',
    ];
    expect(perfGate(block('bench/baselines/micro.json')).saved?.[0]?.target).toBe(
      'bench/baselines/micro.json',
    );
    for (const hostile of [
      'bench/baselines/$(touch pwned).json',
      'bench/baselines/../../x.json',
      '/etc/x.json',
      'bench/baselines/micro.json.bak',
      'bench/baselines/micro.jsonx',
      'bench/baselines/micro.json;x',
    ])
      expect(perfGate(block(hostile)).saved?.[0]?.target).toBeUndefined();
  });
});

describe('digest', () => {
  it('falls back to the last lines before the error, and lists what GitHub annotated', async () => {
    const raw = await capture('aggregate');
    const found = digest(raw);
    expect(found.lines[0]).toBe('── last lines before the error');
    expect(found.lines.slice(1, -3)).toEqual(fallback(cleanLog(raw)));
    expect(found.lines.slice(-3)).toEqual([
      '── errors GitHub annotated',
      '1 failed, 0 cancelled',
      `portability ended 'failure' (planned: '["macos-15"]')`,
    ]);
  });

  it('names each recognizer that found something', async () => {
    const found = digest(await capture('ctest-macos')).lines;
    expect(found.filter((line) => line.startsWith('── '))).toEqual(['── ctest', '── gate']);
  });
});
