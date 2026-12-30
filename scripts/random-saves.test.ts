import { describe, expect, it } from 'bun:test';
import { chmodSync, existsSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { REPO_ROOT } from './lib/git.ts';
import { scratchDir } from './lib/scratch.ts';
import { randomSaves } from './random-saves.ts';

/**
 * A program that lists `suite` tests, `deep` of them when it is told to, writes down the shard it
 * was given with what it was told, and fails in the shard `red`.
 */
async function against(suite: number, deep: number, red: number, part = { index: 1, total: 1 }) {
  using scratch = scratchDir('ulsp-random-saves-');
  const program = join(scratch.dir, 'random_saves');
  const ran = join(scratch.dir, 'ran');
  writeFileSync(
    program,
    `#!/bin/sh
if [ "$1" = --gtest_list_tests ]; then
  n=${suite}; [ "$ULSP_RANDOM_SAVES" = deep ] && n=${deep}
  echo "Seeds/RandomSaves."; i=0
  while [ $i -lt $n ]; do echo "  Agree/$i"; i=$((i + 1)); done
  exit 0
fi
echo "$GTEST_SHARD_INDEX/$GTEST_TOTAL_SHARDS $ULSP_RANDOM_SAVES" >> "${ran}"
[ "$GTEST_SHARD_INDEX" != ${red} ]
`,
  );
  chmodSync(program, 0o755);
  const code = await randomSaves(program, part, 2);
  return { code, ran: existsSync(ran) ? readFileSync(ran, 'utf8').trim().split('\n').sort() : [] };
}

describe('the random saves of the deep run', () => {
  it('runs each shard of its part with the wide ranges, and is red when one is', async () => {
    expect(await against(3, 9, -1)).toEqual({ code: 0, ran: ['0/2 deep', '1/2 deep'] });
    expect((await against(3, 9, 1)).code).toBe(1);
  });

  it('gives two parts every shard once', async () => {
    const parts = [1, 2].map((index) => against(3, 9, -1, { index, total: 2 }));
    const ran = (await Promise.all(parts)).flatMap((part) => part.ran);
    expect(ran).toEqual(['0/4 deep', '1/4 deep', '2/4 deep', '3/4 deep']);
  });

  it('refuses a program that knows no wide ranges: it would pass and prove nothing', async () => {
    expect(await against(3, 3, -1)).toEqual({ code: 1, ran: [] });
  });

  it('asks for a suite that the build has', async () => {
    const { RANDOM_SAVES } = await import('./lib/deep.ts');
    const cmake = await Bun.file(`${REPO_ROOT}/tests/analysis/CMakeLists.txt`).text();
    expect(cmake).toContain(`ulsp_add_test(${RANDOM_SAVES}\n`);
  });
});
