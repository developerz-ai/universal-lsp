import { describe, expect, it } from 'bun:test';

import { NinjaLogError, parseNinjaLog, slowestCompiles } from './ninja-log.ts';

const LOG = [
  '# ninja log v5',
  '0\t900\t1\tengine/CMakeFiles/e.dir/src/a.cpp.o\taaa',
  '0\t4000\t1\ttests/CMakeFiles/t.dir/t.cpp.o\tbbb',
  '4000\t4050\t1\ttests/t\tccc',
  '10\t9010\t1\tgraph-lite/libgraph-lite.so\tddd',
  '0\t1200\t2\tengine/CMakeFiles/e.dir/src/a.cpp.o\taaa',
  '0\t2500\t2\ttests/CMakeFiles/t.dir/cmake_pch.hxx.gch\teee',
  '',
].join('\n');

describe('parseNinjaLog', () => {
  it('keeps the LAST row per output — the log is append-only across builds', () => {
    const edges = parseNinjaLog(LOG);
    expect(edges).toHaveLength(5);
    expect(edges.find((e) => e.output.endsWith('a.cpp.o'))?.ms).toBe(1200);
  });

  it('refuses a file that is not a ninja log, naming what it saw', () => {
    expect(() => parseNinjaLog('{"version": 5}\n')).toThrow(NinjaLogError);
    expect(() => parseNinjaLog('')).toThrow(/expected "# ninja log v<N>"/);
  });

  it('refuses a row it cannot read instead of reporting a wrong time', () => {
    expect(() => parseNinjaLog('# ninja log v5\nabc\tdef\n')).toThrow(/unreadable ninja log row/);
  });
});

describe('slowestCompiles', () => {
  it('ranks objects and precompiled headers slowest first and leaves links out', () => {
    expect(slowestCompiles(parseNinjaLog(LOG), 10).map((e) => [e.output, e.ms])).toEqual([
      ['tests/CMakeFiles/t.dir/t.cpp.o', 4000],
      ['tests/CMakeFiles/t.dir/cmake_pch.hxx.gch', 2500],
      ['engine/CMakeFiles/e.dir/src/a.cpp.o', 1200],
    ]);
  });

  it('returns at most n', () => {
    expect(slowestCompiles(parseNinjaLog(LOG), 1)).toHaveLength(1);
  });
});
