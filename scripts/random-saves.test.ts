import { describe, expect, it } from 'bun:test';
import { chmodSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { scratchDir } from './lib/scratch.ts';
import { randomSaves, SHARDS } from './random-saves.ts';

const all = Array.from({ length: SHARDS }, (_, index) => `${index}/${SHARDS} deep`).sort();

/**
 * A program that takes `more` seeds when it is told to, writes down the shard it was given with what
 * it was told, and fails in the shard `red`. `workers`: how many the machine has.
 */
async function against(more: number, red: number, part = { index: 1, total: 1 }, workers = 2) {
  using scratch = scratchDir('ulsp-random-saves-');
  const program = join(scratch.dir, 'random_saves');
  const ran = join(scratch.dir, 'ran');
  writeFileSync(
    program,
    `#!/bin/sh
[ "$ULSP_RANDOM_SAVES" = deep ] && echo "[ SEEDS    ] ${more} more"
echo "$GTEST_SHARD_INDEX/$GTEST_TOTAL_SHARDS $ULSP_RANDOM_SAVES" >> "${ran}"
mkdir -p "${ran}.now" && touch "${ran}.now/$$"
ls "${ran}.now" | wc -l >> "${ran}.most"
sleep 0.02
rm "${ran}.now/$$"
[ "$GTEST_SHARD_INDEX" != ${red} ]
`,
  );
  chmodSync(program, 0o755);
  const code = await randomSaves(program, part, workers);
  const lines = (path: string) => readFileSync(path, 'utf8').trim().split('\n');
  return { code, ran: lines(ran).sort(), most: Math.max(...lines(`${ran}.most`).map(Number)) };
}

describe('the random saves of the deep run', () => {
  it('runs each shard of its part with the wide ranges, and is red when one is', async () => {
    expect(await against(9, -1)).toMatchObject({ code: 0, ran: all });
    expect((await against(9, 1)).code).toBe(1);
  });

  it('gives two parts every shard once, whatever machine each of them runs on', async () => {
    for (const workers of [
      [4, 2],
      [2, 4],
      [1, 3],
    ]) {
      const parts = workers.map((on, i) => against(9, -1, { index: i + 1, total: 2 }, on));
      const done = await Promise.all(parts);
      expect({ workers, ran: done.flatMap(({ ran }) => ran).sort() }).toEqual({
        workers,
        ran: all,
      });
      // What a machine has says how many run at once, and no more.
      for (const [i, { most }] of done.entries()) expect(most).toBeLessThanOrEqual(workers[i] ?? 0);
    }
  });

  it('refuses a program whose tests took no seed more: it would pass and prove nothing', async () => {
    expect((await against(0, -1)).code).toBe(1);
  });

  it('refuses more parts than there are shards: one would run nothing, and be green', async () => {
    const script = `${REPO_ROOT}/scripts/random-saves.ts`;
    const { code, stderr } = await run(['bun', script, '--part', '1/17'], REPO_ROOT);
    expect({ code, stderr }).toEqual({ code: 2, stderr: expect.stringContaining('16 shards') });
  });

  it('asks for a suite that the build has', async () => {
    const { RANDOM_SAVES } = await import('./lib/deep.ts');
    const cmake = await Bun.file(`${REPO_ROOT}/tests/analysis/CMakeLists.txt`).text();
    expect(cmake).toContain(`ulsp_add_test(${RANDOM_SAVES}\n`);
  });
});
