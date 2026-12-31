import { describe, expect, it } from 'bun:test';
import { existsSync, readFileSync, rmSync } from 'node:fs';

import { has, run } from './cmd.ts';
import { scratchDir } from './scratch.ts';
import { clearTraces, configureTraced, summariseTraces, traceFiles } from './time-trace.ts';

// -ftime-trace is a clang flag; a box without clang cannot run build-times --trace either.
const CLANG = await has('clang++');
const source = (detail: string, dur: number) => ({ name: 'Source', dur, args: { detail } });

describe('summariseTraces', () => {
  it('sums a header over every unit that included it and ranks by total', async () => {
    const summary = await summariseTraces(
      [
        [
          { name: 'Total Frontend', dur: 900_000 },
          { name: 'Total Backend', dur: 100_000 },
          source('/usr/include/gtest/gtest.h', 600_000),
          source('/usr/include/c++/vector', 50_000),
        ],
        [
          { name: 'Total Frontend', dur: 700_000 },
          source('/usr/include/gtest/gtest.h', 500_000),
          // Parsed twice in one unit: still one unit, and both parses are paid for.
          source('/usr/include/c++/vector', 40_000),
          source('/usr/include/c++/vector', 10_000),
        ],
      ],
      10,
    );
    expect(summary.units).toBe(2);
    expect(summary.frontendMs).toBe(1600);
    expect(summary.backendMs).toBe(100);
    expect(summary.headers).toEqual([
      { header: '/usr/include/gtest/gtest.h', ms: 1100, units: 2 },
      { header: '/usr/include/c++/vector', ms: 100, units: 2 },
    ]);
  });

  it('reads begin/end pairs: an end closes the innermost open header', async () => {
    const begin = (detail: string, ts: number) => ({
      name: 'Source',
      ph: 'b',
      ts,
      args: { detail },
    });
    const end = (ts: number) => ({ name: 'Source', ph: 'e', ts });
    const summary = await summariseTraces(
      [[begin('outer.h', 1000), begin('inner.h', 2000), end(5000), end(11_000), end(99_000)]],
      10,
    );
    // outer.h includes inner.h, so its 10 ms contains inner.h's 3 ms. The stray
    // third end has nothing to close and charges nothing.
    expect(summary.headers).toEqual([
      { header: 'outer.h', ms: 10, units: 1 },
      { header: 'inner.h', ms: 3, units: 1 },
    ]);
  });

  it('keeps only the top n headers and ignores events that are not timings', async () => {
    const summary = await summariseTraces(
      [[source('a.h', 3000), source('b.h', 2000), source('c.h', 1000), { name: 'process_name' }]],
      2,
    );
    expect(summary.headers.map((h) => h.header)).toEqual(['a.h', 'b.h']);
  });
});

describe('configureTraced', () => {
  it('leaves a -.json of the checkout alone, and what cmake drops goes to the build tree', async () => {
    using scratch = scratchDir('ulsp-traces-');
    const root = scratch.dir;
    await Bun.write(`${root}/-.json`, 'mine');
    // What CMake 4.5 does with -ftime-trace: a compiler started where cmake was, writing there.
    await Bun.write(
      `${root}/CMakeLists.txt`,
      [
        'cmake_minimum_required(VERSION 3.24)',
        'project(traced LANGUAGES NONE)',
        `execute_process(COMMAND \${CMAKE_COMMAND} -E echo {} OUTPUT_FILE -.json)`,
        '',
      ].join('\n'),
    );
    await Bun.write(
      `${root}/CMakePresets.json`,
      JSON.stringify({
        version: 5,
        configurePresets: [
          { name: 'trace', generator: 'Ninja', binaryDir: `\${sourceDir}/build/\${presetName}` },
        ],
      }),
    );
    const dir = await configureTraced(root);
    expect(readFileSync(`${root}/-.json`, 'utf8')).toBe('mine');
    expect(existsSync(`${dir}/-.json`)).toBe(true);
    expect(existsSync(`${dir}/CMakeCache.txt`)).toBe(true);
  });
});

describe('traceFiles + clearTraces', () => {
  it('clears the traces of an earlier build and nothing else', async () => {
    const dir = scratchDir('ulsp-traces-').dir;
    try {
      // Ninja cleans the outputs it knows; a trace is a side effect of a compile
      // flag, so the one beside a source since removed from its target stays.
      const stale = `${dir}/tests/CMakeFiles/suite.dir/removed.cpp.json`;
      const other = `${dir}/CMakeFiles/app.dir/settings.json`;
      const reply = `${dir}/.cmake/api/v1/reply/index.json`;
      // What a clang killed mid-write leaves: a trace by its head, not JSON.
      const truncated = `${dir}/tests/CMakeFiles/suite.dir/killed.cpp.json`;
      await Bun.write(stale, JSON.stringify({ traceEvents: [source('gone.h', 1000)] }));
      await Bun.write(truncated, '{"traceEvents":[{"pid":1,"na');
      await Bun.write(other, JSON.stringify({ unrelated: true }));
      // Begins like a trace, but not in a target's object directory: not the compiler's.
      const elsewhere = `${dir}/CMakeFiles/pkgRedirects/lookalike.json`;
      await Bun.write(elsewhere, '{"traceEvents":false}');
      await Bun.write(reply, JSON.stringify({ traceEvents: [] }));

      // Reading says which file is broken; clearing never parses, so it cannot be stopped by one.
      const read = async () => {
        for await (const _ of traceFiles(dir));
      };
      await expect(read()).rejects.toThrow(new RegExp(`${truncated} is not valid JSON`));
      await clearTraces(dir);
      const found: string[] = [];
      for await (const t of traceFiles(dir)) found.push(t.path);
      expect(found).toEqual([]);

      expect(existsSync(truncated)).toBe(false);
      expect(existsSync(stale)).toBe(false);
      expect(existsSync(other)).toBe(true);
      expect(existsSync(elsewhere)).toBe(true);
      expect(existsSync(reply)).toBe(true);
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  it.skipIf(!CLANG)(
    'finds the traces a real clang build writes, the precompiled header included',
    async () => {
      const dir = scratchDir('ulsp-traces-').dir;
      try {
        await Bun.write(`${dir}/src/slow.hpp`, '#include <vector>\n');
        await Bun.write(
          `${dir}/src/main.cpp`,
          'int main() { return std::vector<int>{}.size(); }\n',
        );
        await Bun.write(
          `${dir}/src/CMakeLists.txt`,
          [
            'cmake_minimum_required(VERSION 3.24)',
            'project(traced LANGUAGES CXX)',
            'add_executable(app main.cpp)',
            'target_precompile_headers(app PRIVATE slow.hpp)',
            '',
          ].join('\n'),
        );
        const cmake = async (...args: string[]) => {
          // From there: with CMake 4.5 clang leaves a trace called `-.json` where cmake was started.
          const res = await run(['cmake', ...args], dir);
          if (res.code !== 0)
            throw new Error(`cmake ${args.join(' ')}:\n${res.stdout}${res.stderr}`);
        };
        await cmake(
          '-S',
          `${dir}/src`,
          '-B',
          `${dir}/build`,
          '-DCMAKE_CXX_COMPILER=clang++',
          '-DCMAKE_CXX_FLAGS=-ftime-trace',
          '-DCMAKE_CXX_COMPILER_LAUNCHER=',
        );
        await cmake('--build', `${dir}/build`);

        const traces: Array<{ path: string; headers: string[] }> = [];
        for await (const t of traceFiles(`${dir}/build`)) {
          const summary = await summariseTraces([t.events], 1000);
          traces.push({ path: t.path, headers: summary.headers.map((h) => h.header) });
        }
        const unit = traces.find((t) => t.path.endsWith('/main.cpp.json'));
        const pch = traces.find((t) => t.path.includes('cmake_pch') && t !== unit);
        expect(unit).toBeDefined();
        // <vector> is parsed once, into the PCH: only that trace holds its cost.
        expect(pch?.headers.some((h) => h.endsWith('/vector'))).toBe(true);
        expect(unit?.headers.some((h) => h.endsWith('/vector'))).toBe(false);
      } finally {
        rmSync(dir, { recursive: true, force: true });
      }
    },
    120_000,
  );
});
