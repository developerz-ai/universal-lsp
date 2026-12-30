import { describe, expect, it } from 'bun:test';
import { chmodSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { fixture } from '../lib/fixture.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import {
  checkAnswer,
  collected,
  growth,
  MANY,
  MAX_PER_FILE,
  QUERIES,
  stillClock,
  tooSteep,
} from './query-growth.ts';

describe('query growth', () => {
  it('passes what the verbs cost today and fails what #150 made of symbol', () => {
    // Both measured with callgrind on release builds, 100 and 800 files.
    const before = growth('symbol Store50', 121_670_283, 172_385_701);
    const after = growth('symbol Store50', 116_624_567, 131_853_852);
    expect([before.perFile, after.perFile]).toEqual([72_451, 21_756]);
    expect(tooSteep([before, after])).toEqual([before]);
  });

  it('refuses a run callgrind did not count', () => {
    expect(collected('==12== Collected : 4005138\n')).toBe(4_005_138);
    expect(() => collected('==12== Collected : 0\n')).toThrow('no instruction count');
    expect(() => collected('')).toThrow('no instruction count');
  });

  /** What a right answer to each verb looks like, as far as the gate reads it. */
  const answers = Object.fromEntries(
    QUERIES.map(({ args, answer: { field, key, value } }) => [
      args[0],
      JSON.stringify({ status: 'ok', data: { [field]: key ? [{ [key]: value }] : value } }),
    ]),
  );

  it('refuses an answer that does not hold the expected symbol', () => {
    for (const query of QUERIES) {
      const right = answers[query.args[0] as string] as string;
      expect(() => checkAnswer(query, right)).not.toThrow();
      const { field, key, value } = query.answer;
      const printed = (data: unknown) => JSON.stringify({ data });
      const wrongs = ['', '{}', 'null', right.slice(0, -1), printed({ query: value, [field]: [] })];
      if (key)
        wrongs.push(printed({ [field]: [{ [key]: `${value}.bak` }, { other: value }, null] }));
      for (const wrong of wrongs)
        expect(() => checkAnswer(query, wrong)).toThrow(`did not answer "${value}"`);
    }
  });

  /**
   * The script, with a valgrind that reports `cost(files)` instructions for `symbol`, and a ulsp
   * whose answer to it at full speed is `whole`.
   */
  async function gate(perFile: number, code = 0, symbol = answers.symbol, whole = symbol) {
    const said = (symbol?: string) =>
      Object.entries({ ...answers, symbol }).map(([verb, json]) => [verb, `echo '${json}' ;;`]);
    const fx = await fixture({
      ulsp: `#!/bin/sh
case "$1" in
${said(whole)
  .map(([verb, echo]) => `${verb}) ${echo}`)
  .join('\n')}
esac
`,
      'bin/valgrind': `#!/bin/sh
files=$(ls src | wc -l)
case "$*" in *symbol*) each=${perFile} ;; *) each=20000 ;; esac
echo "==1== Collected : $((100000000 + files * each))" >&2
case "$*" in
${said(symbol)
  .map(([verb, echo]) => `*"ulsp ${verb} "*) ${echo}`)
  .join('\n')}
esac
exit ${code}
`,
    });
    for (const file of ['ulsp', 'bin/valgrind']) chmodSync(join(fx.root, file), 0o755);
    try {
      return await run(
        ['bun', 'run', `${REPO_ROOT}/scripts/perf/query-growth.ts`, join(fx.root, 'ulsp')],
        REPO_ROOT,
        { ...process.env, PATH: `${fx.root}/bin:${process.env.PATH}` },
      );
    } finally {
      fx.dispose();
    }
  }

  it.skipIf(process.platform !== 'linux')(
    'fails naming the verb that grows',
    async () => {
      // Side by side: each waits two seconds for its files to settle.
      const more = (data: object) => {
        const right = JSON.parse(answers.symbol as string);
        return JSON.stringify({ ...right, data: { ...right.data, ...data } });
      };
      const [flat, steep, silent, crashed, unsure, timed] = await Promise.all([
        gate(MAX_PER_FILE),
        gate(MAX_PER_FILE + 1),
        gate(1, 0, ''),
        gate(1, 3),
        gate(1, 0, more({ uncertain_lines: [415] })),
        gate(1, 0, more({ index: { open_ms: 512 } }), more({ index: { open_ms: 3 } })),
      ]);
      expect(flat).toMatchObject({ code: 0, stderr: '' });
      expect(steep.code).toBe(1);
      expect(steep.stderr).toContain("query cost: 'symbol Store50' over");
      expect(silent.code).toBe(1);
      expect(silent.stderr).toContain('ulsp symbol Store50 did not answer "src/store_50.py"');
      expect(crashed.code).toBe(1);
      // They run side by side: the first to fail is the one named.
      const verbs = QUERIES.map(({ args }) => args.join(' ')).join('|');
      expect(crashed.stderr).toMatch(new RegExp(`ulsp (${verbs}) exited 3: ==1==`));
      expect(MANY).toBe(800);
      expect(unsure.code).toBe(0); // the same at full speed: it is what the answer is
      expect(timed).toMatchObject({ code: 0, stderr: '' }); // how long the index took is no answer
    },
    60_000,
  );

  it.skipIf(process.platform !== 'linux')(
    'refuses a count of an answer that a time limit cut short',
    async () => {
      const right = JSON.parse(answers.symbol as string);
      const cut = { ...right, data: { ...right.data, uncertain_lines: [415, 464] } };
      const result = await gate(1, 0, JSON.stringify(cut), answers.symbol);
      expect(result.code).toBe(1);
      expect(result.stderr).toContain('ulsp symbol Store50 answers otherwise under callgrind');
      expect(result.stderr).toContain('"uncertain_lines":[415,464]');
    },
    30_000,
  );

  it.skipIf(process.platform !== 'linux')('stops the clock that those limits read', async () => {
    using scratch = scratchDir('still-clock-');
    const still = await stillClock(scratch.dir);
    await Bun.write(
      `${scratch.dir}/main.c`,
      `#include <stdio.h>
#include <time.h>
int main(void) {
    struct timespec used, now;
    for (volatile int i = 0; i < 1000000; ++i) {}
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &used);
    clock_gettime(CLOCK_MONOTONIC, &now);
    printf("%d %d", used.tv_sec == 0 && used.tv_nsec == 0, now.tv_sec != 0 || now.tv_nsec != 0);
}
`,
    );
    const main = `${scratch.dir}/main`;
    expect((await run(['cc', '-o', main, `${main}.c`])).stderr).toBe('');
    const env = { ...process.env, LD_PRELOAD: still };
    expect([(await run([main])).stdout, (await run([main], undefined, env)).stdout]).toEqual([
      '0 1',
      '1 1',
    ]);
  });
});
