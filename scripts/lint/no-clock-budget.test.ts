import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './no-clock-budget.ts';

describe('no-clock-budget', () => {
  it('flags a test that times what it tests, however it reads the time', async () => {
    const fx = await fixture({
      'tests/analysis/wall_test.cpp': [
        'const auto start = std::chrono::steady_clock::now();',
        'work();',
        'EXPECT_LT(std::chrono::steady_clock::now() - start, 1s);',
      ].join('\n'),
      'tests/engine/cpu_test.cpp': 'const auto t = core::thread_cpu_time();\n',
      'tests/support/usage.hpp': '::getrusage(RUSAGE_SELF, &usage);\n',
      'tests/graph-lite/posix_test.cpp': 'clock_gettime(CLOCK_MONOTONIC, &t);\n',
    });
    const findings = await run(fx.root, {});
    expect(findings.map((f) => `${f.file}:${f.line}`).sort()).toEqual([
      'tests/analysis/wall_test.cpp:3',
      'tests/engine/cpu_test.cpp:1',
      'tests/graph-lite/posix_test.cpp:1',
      'tests/support/usage.hpp:1',
    ]);
    expect(findings[0]?.message).toContain('tests/support/steps.hpp');
    fx.dispose();
  });

  it('passes dates, a clock the test drives, comments, benches and code that is no test', async () => {
    const fx = await fixture({
      'tests/engine/good_test.cpp': [
        '// not steady_clock::now(): see steps.hpp',
        'clock.advance(150ms);',
        'EXPECT_EQ(clock.now(), then);',
        'const auto today = std::chrono::system_clock::now();',
      ].join('\n'),
      'tests/analysis/search_bench.cpp': 'const auto t = std::chrono::steady_clock::now();\n',
      'engine/src/a.cpp': 'const auto t = std::chrono::steady_clock::now();\n',
    });
    expect(await run(fx.root, {})).toEqual([]);
    fx.dispose();
  });

  it('holds a pinned file to the reads it has, and the list to the files there are', async () => {
    const wait = 'const auto until = std::chrono::steady_clock::now() + 30s;\n';
    const fx = await fixture({ 'tests/a_test.cpp': wait, 'tests/b_test.cpp': wait + wait });
    const pin = { reads: 1, reason: 'gives up' };
    const pins = { 'tests/a_test.cpp': pin, 'tests/b_test.cpp': pin, 'tests/gone_test.cpp': pin };
    expect((await run(fx.root, pins)).map((f) => f.message)).toEqual([
      expect.stringContaining('reads a clock 2 times'),
      expect.stringContaining('names tests/gone_test.cpp'),
    ]);
    fx.dispose();
  });
});
