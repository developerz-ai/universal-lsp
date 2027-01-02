import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import { type Cost, compared, counted, type Row, table, verdict } from './release-cost.ts';

setDefaultTimeout(60_000);

const cost = (instructions: number, files = 1, symbols = 10): Cost => ({
  instructions,
  files,
  symbols,
});
const rows = (now: Record<string, number>): Row[] =>
  Object.entries(now).map(([language, n]) => compared(language, cost(100e6), cost(n * 1e6)));

describe('the cost of the binary that ships', () => {
  it('reads the count out of what cachegrind says', () => {
    const said = '==7== \n==7== I refs:        110,115,218\n==7== ERROR SUMMARY: 0\n';
    expect(counted(said)).toBe(110_115_218);
    expect(counted('==7== I   refs:      85,541')).toBe(85_541);
    for (const none of ['', '==7== I refs:        0', 'valgrind: no such tool'])
      expect(() => counted(none)).toThrow('reported no instruction count');
  });

  it('is red for one language, whatever the others cost, and names it and where to look', () => {
    // The first rehearsal of 1.7 beside 1.6.0: nothing else took more than 6% more.
    const why = verdict(rows({ ruby: 88, go: 95, elixir: 178.9, css: 104 }), '1.6.0') ?? '';
    expect(why).toContain('than ulsp 1.6.0: elixir +78.9%.');
    expect(why).toContain('init tests/plugins/elixir');
    expect(why).toContain('memmove');
  });

  it('is green for what got cheaper, and for the little that each release adds', () => {
    expect(verdict(rows({ cmake: 69, css: 107, go: 114.9 }), '1.6.0')).toBeUndefined();
  });

  it('compares no language whose files the last release did not read, and says so', () => {
    const fresh = compared('zig', cost(7e6, 0, 0), cost(90e6, 2, 40));
    const all = [...rows({ c: 100, go: 101, lua: 99, r: 100 }), fresh];
    expect(verdict(all, '1.7.0')).toBeUndefined();
    expect(table(all, '1.7.0')).toContain('| zig | 7.0M | 90.0M | 0 → 2 files | 0 → 40 |');
  });

  it('fails where it compared nothing, or next to nothing', () => {
    expect(() => verdict([], '1.7.0')).toThrow('0 of 0 languages can be compared');
    const unread = compared('go', cost(7e6, 0), cost(90e6));
    expect(() => verdict([unread, ...rows({ c: 100 })], '1.7.0')).toThrow('1 of 2 languages');
  });
});

describe('scripts/perf/release-cost.ts', () => {
  /** Two binaries of sh, and a valgrind that counts what each says: `slow` in Elixir alone. */
  async function measure(slow: number) {
    using scratch = scratchDir('ulsp-release-cost-test-');
    const write = async (name: string, lines: string) => {
      const path = join(scratch.dir, name);
      await Bun.write(path, `#!/bin/sh\n${lines}\n`);
      chmodSync(path, 0o755);
      return path;
    };
    const ulsp = (version: string, elixir: number) => `case "$1" in
--version) echo ${version} ;;
init)
  [ "$ULSP_MAX_THREADS" = 1 ] && [ -z "$(ls -A "$XDG_CACHE_HOME")" ] || exit 9
  case "$2" in */elixir) n=${elixir} ;; *) n=1000000 ;; esac
  echo "==1== I refs:        $n" >&2
  echo '{"data":{"index":{"files":1,"symbols":2}}}' ;;
esac`;
    await write('valgrind', 'while [ "$1" != "${1#--}" ]; do shift; done; exec "$@"');
    const now = await write('now', ulsp('1.8.0', slow));
    const last = await write('last', ulsp('1.7.0', 1_000_000));
    const argv = [process.execPath, 'run', `${REPO_ROOT}/scripts/perf/release-cost.ts`, now];
    return await run([...argv, '--against', last], scratch.dir, {
      ...process.env,
      PATH: `${scratch.dir}:${process.env.PATH}`,
    });
  }

  it('indexes the samples of each language with both, each from nothing and by one thread', async () => {
    const same = await measure(1_100_000);
    expect(same).toMatchObject({ code: 0, stderr: '' });
    expect(same.stdout).toContain('ulsp 1.8.0 against 1.7.0, over the samples of ');
    expect(same.stdout).toContain('| elixir | 1.0M | 1.1M | +10.0% | 2 |');

    const dearer = await measure(1_200_000);
    expect(dearer.code).toBe(1);
    expect(dearer.stderr).toContain('than ulsp 1.7.0: elixir +20.0%.');
  });
});
