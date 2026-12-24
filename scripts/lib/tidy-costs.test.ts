import { describe, expect, it } from 'bun:test';

import { REPO_ROOT, trackedFiles } from './git.ts';
import { lintSources, parseTidyCosts, parseTidyLog, refreshedCosts } from './tidy-scope.ts';

describe('the cost table', () => {
  it('knows most of what is linted today', async () => {
    // At 326 unknown files of 821, each at the median, one shard ran 528 s beside one of 301.
    const costs = await Bun.file(`${REPO_ROOT}/scripts/lib/tidy-costs.json`).json();
    const files = lintSources(await trackedFiles());
    const unknown = files.filter((file) => !(file in costs));
    const fix = '(gh run view <id> --log; gh run view <id2> --log) | bun run scripts/tidy-costs.ts';
    expect({ fix, stale: unknown.length > files.length / 5 }).toEqual({ fix, stale: false });
  });

  it('keeps what the logs do not have, at their speed, while the file is there', () => {
    const known = { 'a.cpp': 10, 'b.cpp': 20, 'c.cpp': 1, 'quiet.cpp': 6, 'gone.cpp': 9 };
    const seen = { 'a.cpp': 15, 'b.cpp': 30, 'c.cpp': 9, 'new.cpp': 4 };
    const files = ['a.cpp', 'b.cpp', 'c.cpp', 'new.cpp', 'quiet.cpp', 'unseen.cpp'];
    expect(refreshedCosts(known, seen, files)).toEqual({
      'a.cpp': 15,
      'b.cpp': 30,
      'c.cpp': 9,
      'new.cpp': 4,
      'quiet.cpp': 9, // those runs took half as long again
    });
    expect(refreshedCosts({ 'quiet.cpp': 6 }, { 'new.cpp': 4 }, files)).toEqual({
      'new.cpp': 4,
      'quiet.cpp': 6, // no file in both to tell the speed by
    });
  });

  it('rejects anything but positive seconds, naming the file', () => {
    expect(() => parseTidyCosts([], 'x.json')).toThrow('expected an object');
    expect(() => parseTidyCosts({}, 'x.json')).toThrow('no entries');
    expect(() => parseTidyCosts({ 'a.cpp': 0 }, 'x.json')).toThrow("'a.cpp' costs 0");
    expect(() => parseTidyCosts({ 'a.cpp': '3' }, 'x.json')).toThrow('\'a.cpp\' costs "3"');
    expect(parseTidyCosts({ 'a.cpp': 2.5 }, 'x.json')).toEqual({ 'a.cpp': 2.5 });
  });

  it('reads the per-file lines of a tidy run, CI log prefixes and colours included', () => {
    const log = [
      'clang-tidy (1/8)\tclang-tidy\t2026-12-08T09:25:11Z \x1b[32m✔\x1b[0m  engine/src/a.cpp \x1b[2m12.5s\x1b[0m',
      '✖  engine/include/engine/b.hpp 3.0s',
      '▸ clang-tidy: 2 file(s), -j4 shard 1/8 of every source (--all)',
      '✔  clang-tidy clean: 2 file(s) 15.5s',
    ].join('\n');
    expect(parseTidyLog(log)).toEqual({
      'engine/src/a.cpp': 12.5,
      'engine/include/engine/b.hpp': 3,
    });
    // Two runs' logs, concatenated: each file costs the mean.
    expect(parseTidyLog(`${log}\n✔  engine/src/a.cpp 17.5s`)['engine/src/a.cpp']).toBe(15);
  });
});
