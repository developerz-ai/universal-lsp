import { describe, expect, it } from 'bun:test';
import { chmodSync, mkdirSync, utimesSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';

/**
 * Two jobs of one pull request against a `gh` that serves what the first one packed: what the
 * second finds, what it hands on, and that a missing donor is never an error.
 */
async function bench() {
  const scratch = scratchDir('ulsp-handover-test-');
  const root = scratch.dir;
  const served = join(root, 'served');
  mkdirSync(join(root, 'bin'));
  mkdirSync(served);
  // gh run download <run> -R <repo> -p <pattern> -D <dir>: a directory for each artifact.
  await Bun.write(
    join(root, 'bin/gh'),
    `#!/bin/sh\n[ "$1 $2 $6" = "run download -p" ] || exit 9\ncd "${served}/$3" || exit 1\ncp -r $7 "$9"\n`,
  );
  chmodSync(join(root, 'bin/gh'), 0o755);
  const job = (name: string) => {
    const dir = join(root, name, 'cache');
    const temp = join(root, name, 'temp');
    mkdirSync(dir, { recursive: true });
    mkdirSync(temp, { recursive: true });
    const script = async (...argv: string[]) => {
      const env = {
        ...process.env,
        PATH: `${root}/bin:${process.env.PATH}`,
        RUNNER_TEMP: temp,
        GITHUB_OUTPUT: join(temp, 'out'),
        GITHUB_REPOSITORY: 'o/r',
        DONOR_RUNS: '[12, 11]',
      };
      const done = await run(
        ['bun', 'run', `${REPO_ROOT}/scripts/ci/handover.ts`, ...argv],
        REPO_ROOT,
        env,
      );
      expect({ argv, code: done.code, err: done.stderr }).toMatchObject({ argv, code: 0 });
      return done.stdout;
    };
    const write = async (file: string, text: string, age = 0) => {
      await Bun.write(join(dir, file), text);
      const at = Date.now() / 1000 - age;
      utimesSync(join(dir, file), at, at);
    };
    return { dir, script, write, read: (file: string) => Bun.file(join(dir, file)).text() };
  };
  return { served, job, [Symbol.dispose]: () => scratch[Symbol.dispose]() };
}

const DAY = 86_400;
const touch = (path: string) => utimesSync(path, new Date(), new Date());
const inTar = async (dir: string) =>
  (await run(['tar', '-tf', join(dir, 'added.tar')])).stdout.split('\n').filter(Boolean).sort();

describe('the handover between CI runs', () => {
  it('carries what a job added, and drops what the next one no longer uses', async () => {
    using b = await bench();
    const first = b.job('first');
    await first.write('a/mainR', 'from main', DAY);
    await first.write('a/manifestM', 'one entry', DAY);
    await first.write('0/stats', '1', DAY);
    expect(await first.script('fetch', first.dir, 'objects-asan-1')).toContain('no donor has it');
    await first.write('b/newR', 'compiled');
    await first.write('b/soonStaleR', 'compiled');
    await first.write('a/manifestM', 'two entries');
    await first.write('0/stats', '2');
    touch(join(first.dir, 'a/mainR')); // A hit on main's object.
    const given = join(b.served, '11', 'objects-asan-1');
    await first.script('pack', first.dir, given);
    expect(await inTar(given)).toEqual(['a/manifestM', 'b/newR', 'b/soonStaleR']);

    const second = b.job('second');
    await second.write('a/manifestM', 'one entry', DAY);
    expect(await second.script('fetch', second.dir, 'objects-asan-1')).toContain('from run 11');
    expect(await second.read('b/newR')).toBe('compiled');
    expect(await second.read('a/manifestM')).toBe('two entries');
    // The next build hits one of the first job's objects and adds none.
    await Bun.sleep(20);
    touch(join(second.dir, 'b/newR'));
    const again = join(b.served, '12', 'objects-asan-1');
    await second.script('pack', second.dir, again);
    expect(await inTar(again)).toEqual(['b/newR']);
  });

  it('keeps what is never renewed when asked, and leaves out what main already had', async () => {
    using b = await bench();
    const first = b.job('first');
    await first.write('mainVerdict', 'from main', DAY);
    await first.script('fetch', first.dir, 'objects-tidy-*');
    await first.write('verdict', 'clean');
    await first.script('pack', first.dir, join(b.served, '11/objects-tidy-0'), '--keep');
    const second = b.job('second');
    await second.write('mainVerdict', 'from main', DAY);
    await second.script('fetch', second.dir, 'objects-tidy-*');
    // Replayed, and nothing marks that it was.
    await second.script('pack', second.dir, join(b.served, '12/objects-tidy-0'), '--keep');
    expect(await inTar(join(b.served, '12/objects-tidy-0'))).toEqual(['verdict']);
  });

  it('takes every artifact a pattern names, and goes on past a damaged one', async () => {
    using b = await bench();
    const giver = b.job('giver');
    await giver.script('fetch', giver.dir, 'objects-tidy-*');
    await giver.write('b/verdict', 'clean');
    await giver.script('pack', giver.dir, join(b.served, '12/objects-tidy-1'));
    await Bun.write(join(b.served, '12/objects-tidy-0/added.tar'), 'not a tar');
    const job = b.job('taker');
    const said = await job.script('fetch', job.dir, 'objects-tidy-*');
    expect(said).toContain('::warning::objects-tidy-0');
    expect(said).toContain('objects-tidy-1: from run 12');
    expect(await job.read('b/verdict')).toBe('clean');
  });
});
