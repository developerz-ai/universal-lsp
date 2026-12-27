import { describe, expect, it } from 'bun:test';
import { chmodSync, lstatSync, mkdirSync, statSync, symlinkSync, utimesSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';

/**
 * Two jobs of one pull request against a `gh` that serves what the first one packed: what the
 * second finds, what it hands on, and that a missing donor is never an error.
 */
async function bench(event = 'pull_request', ref = 'refs/heads/main') {
  const scratch = scratchDir('ulsp-handover-test-');
  const root = scratch.dir;
  const served = join(root, 'served');
  mkdirSync(join(root, 'bin'));
  mkdirSync(served);
  // gh run download <run> -R <repo> -p <pattern> -D <dir>: a directory for each artifact.
  // One with a file <artifact>.refused beside it fails.
  // gh api repos/<repo>/actions/runs/<run>/artifacts?…: their names.
  await Bun.write(
    join(root, 'bin/gh'),
    `#!/bin/sh
if [ "$1" = api ]; then run=\${2%/artifacts*}; ls "${served}/\${run##*/}" 2> /dev/null; exit 0; fi
[ "$1 $2 $6" = "run download -p" ] || exit 9
cd "${served}/$3" && [ ! -e "$7.refused" ] || exit 1
cp -r $7 "$9"
`,
  );
  chmodSync(join(root, 'bin/gh'), 0o755);
  const job = (name: string) => {
    const dir = join(root, name, 'cache');
    const temp = join(root, name, 'temp');
    mkdirSync(dir, { recursive: true });
    mkdirSync(temp, { recursive: true });
    const attempt = (...argv: string[]) => {
      const env = {
        ...process.env,
        PATH: `${root}/bin:${process.env.PATH}`,
        RUNNER_TEMP: temp,
        GITHUB_OUTPUT: join(temp, 'out'),
        GITHUB_REPOSITORY: 'o/r',
        DONOR_RUNS: '[12, 11]',
        GITHUB_RUN_ID: '20',
        GITHUB_EVENT_NAME: event,
        GITHUB_REF: ref,
      };
      return run(['bun', 'run', `${REPO_ROOT}/scripts/ci/handover.ts`, ...argv], REPO_ROOT, env);
    };
    const script = async (...argv: string[]) => {
      const done = await attempt(...argv);
      expect({ argv, code: done.code, err: done.stderr }).toMatchObject({ argv, code: 0 });
      return done.stdout;
    };
    const write = async (file: string, text: string, age = 0) => {
      await Bun.write(join(dir, file), text);
      const at = Date.now() / 1000 - age;
      utimesSync(join(dir, file), at, at);
    };
    const read = (file: string) => Bun.file(join(dir, file)).text();
    return { dir, attempt, script, write, read };
  };
  return { served, job, [Symbol.dispose]: () => scratch[Symbol.dispose]() };
}

/** Names as ccache 4.9 (Ubuntu's) writes a result and a manifest, and as tidy-cache.ts an entry. */
const digest = (name: string) => new Bun.CryptoHasher('sha256').update(name).digest('hex');
const result = (name: string) =>
  `${digest(name)[0]}/${digest(name)[1]}/${digest(name).slice(2, 32)}R`;
const manifest = (name: string) => result(name).replace(/R$/, 'M');
const verdict = (name: string) => `${digest(name).slice(0, 32)}.json`;

const DAY = 86_400;
const touch = (path: string) => utimesSync(path, new Date(), new Date());
const inTar = async (dir: string) =>
  (await run(['tar', '-tf', join(dir, 'added.tar')])).stdout.split('\n').filter(Boolean).sort();

describe('the handover between CI runs', () => {
  it('carries what a job added, and drops what the next one no longer uses', async () => {
    using b = await bench();
    const first = b.job('first');
    await first.write(result('main'), 'from main', DAY);
    await first.write(manifest('of a source'), 'one entry', DAY);
    await first.write('0/stats', '1', DAY);
    expect(await first.script('fetch', first.dir, 'objects-asan-1')).toContain('no donor has it');
    await first.write(result('new'), 'compiled');
    await first.write(result('soonStale'), 'compiled');
    await first.write(manifest('of a source'), 'two entries');
    await first.write('0/stats', '2');
    touch(join(first.dir, result('main'))); // A hit on main's object.
    const given = join(b.served, '11', 'objects-asan-1');
    await first.script('pack', first.dir, given);
    expect(await inTar(given)).toEqual(
      [manifest('of a source'), result('new'), result('soonStale')].sort(),
    );

    const second = b.job('second');
    await second.write(manifest('of a source'), 'one entry', DAY);
    expect(await second.script('fetch', second.dir, 'objects-asan-1')).toContain('from run 11');
    // Laid with the donor's time, never the copy's: else a copy made in the very
    // millisecond fetch marks reads as this run's work.
    const written = statSync(join(first.dir, result('soonStale'))).mtimeMs;
    expect(statSync(join(second.dir, result('soonStale'))).mtimeMs).toBeLessThanOrEqual(written);
    expect(await second.read(result('new'))).toBe('compiled');
    expect(await second.read(manifest('of a source'))).toBe('two entries');
    // The next build hits one of the first job's objects and adds none.
    await Bun.sleep(20);
    touch(join(second.dir, result('new')));
    const again = join(b.served, '12', 'objects-asan-1');
    await second.script('pack', second.dir, again);
    expect(await inTar(again)).toEqual([result('new')]);
  });

  it('keeps what is never renewed when asked, and leaves out what main already had', async () => {
    using b = await bench();
    const first = b.job('first');
    await first.write(verdict('mainVerdict'), 'from main', DAY);
    await first.script('fetch', first.dir, 'objects-tidy-*');
    await first.write(verdict('own'), 'clean');
    await first.script('pack', first.dir, join(b.served, '11/objects-tidy-0'), '--keep');
    const second = b.job('second');
    await second.write(verdict('mainVerdict'), 'from main', DAY);
    await second.script('fetch', second.dir, 'objects-tidy-*');
    // Replayed, and nothing marks that it was.
    await second.script('pack', second.dir, join(b.served, '12/objects-tidy-0'), '--keep');
    expect(await inTar(join(b.served, '12/objects-tidy-0'))).toEqual([verdict('own')]);
  });

  it('with --own, hands on only what this job made: six shards carry the donor once', async () => {
    using b = await bench();
    const first = b.job('first');
    await first.script('fetch', first.dir, 'objects-tidy-*');
    await first.write(verdict('donorVerdict'), 'clean');
    await first.script('pack', first.dir, join(b.served, '11/objects-tidy-0'), '--keep');
    const shard = b.job('shard2');
    await shard.script('fetch', shard.dir, 'objects-tidy-*');
    expect(await shard.read(verdict('donorVerdict'))).toBe('clean');
    await shard.write(verdict('ownVerdict'), 'clean');
    const out = join(b.served, '12/objects-tidy-1');
    await shard.script('pack', shard.dir, out, '--keep', '--own');
    expect(await inTar(out)).toEqual([verdict('ownVerdict')]);
  });

  it('of a verdict two shards hand on, lays the newer one, whichever artifact comes first', async () => {
    // Shard 1 carries what its own donor gave: verdicts the other shards have made again since.
    // Laid after theirs, those threw away the work of four shards of six, on every push.
    using b = await bench();
    for (const [artifact, old, fresh] of [
      ['objects-tidy-0', verdict('b'), verdict('a')],
      ['objects-tidy-1', verdict('a'), verdict('b')],
    ] as const) {
      const giver = b.job(artifact);
      await giver.script('fetch', giver.dir, 'objects-tidy-*');
      await giver.write(old, 'stale', DAY);
      await giver.write(fresh, 'fresh');
      await giver.script('pack', giver.dir, join(b.served, '11', artifact), '--keep');
      // Served last: a giver must not find the other's.
      await run(['mv', join(b.served, '11'), join(b.served, `held-${artifact}`)]);
    }
    mkdirSync(join(b.served, '12'));
    for (const artifact of ['objects-tidy-0', 'objects-tidy-1'])
      await run(['mv', join(b.served, `held-${artifact}`, artifact), join(b.served, '12')]);
    const job = b.job('taker');
    await job.write(verdict('a'), 'main has this too');
    await job.script('fetch', job.dir, 'objects-tidy-*');
    expect([await job.read(verdict('a')), await job.read(verdict('b'))]).toEqual([
      'fresh',
      'fresh',
    ]);
  });

  it('lays only regular files: a link in a donor archive never lands', async () => {
    using b = await bench();
    const giver = join(b.served, '12/objects-tidy-0');
    using made = scratchDir('ulsp-handover-link-');
    await Bun.write(join(made.dir, verdict('own')), 'clean');
    symlinkSync('/etc/passwd', join(made.dir, verdict('link')));
    mkdirSync(giver, { recursive: true });
    const packed = await run(['tar', '-cf', join(giver, 'added.tar'), '-C', made.dir, '.']);
    expect(packed.code).toBe(0);
    const job = b.job('taker');
    const said = await job.script('fetch', job.dir, 'objects-tidy-*');
    expect(await job.read(verdict('own'))).toBe('clean');
    expect(() => lstatSync(join(job.dir, verdict('link')))).toThrow();
    expect(said).toContain('1 file that is no cache entry left out');
  });

  it('lays cache entries and nothing that tells a tool what to do', async () => {
    // ccache reads <dir>/ccache.conf, and runs the `prefix_command` it names before every compile.
    using b = await bench();
    using made = scratchDir('ulsp-handover-config-');
    // As ccache 4.14 names an entry, in a cache two and four directories deep.
    const entries = [
      result('4.9'),
      manifest('4.9'),
      `0/a/${'c4'.repeat(19)}`,
      `0/a/1/2/${'c4'.repeat(18)}`,
    ];
    const others = [
      'ccache.conf',
      '0/ccache.conf',
      '0/stats',
      'tmp/x',
      'lock/x',
      `0/a/${'c4'.repeat(19)}.conf`,
      '.clang-tidy',
      'compile_commands.json',
    ];
    for (const file of [...entries, verdict('own'), ...others])
      await Bun.write(join(made.dir, file), 'given');
    const giver = join(b.served, '12/objects-asan-0');
    mkdirSync(giver, { recursive: true });
    await run(['tar', '-cf', join(giver, 'added.tar'), '-C', made.dir, '.']);
    const job = b.job('taker');
    await job.write('ccache.conf', "main's");
    const said = await job.script('fetch', job.dir, 'objects-asan-*');
    expect(said).toContain(`${others.length} files that are no cache entry left out`);
    const laid = [...new Bun.Glob('**/*').scanSync({ cwd: job.dir, dot: true })].sort();
    expect(laid).toEqual([...entries, verdict('own'), 'ccache.conf'].sort());
    expect(await job.read('ccache.conf')).toBe("main's");
    // Nor does a job hand on what it would not take.
    touch(join(job.dir, 'ccache.conf'));
    const out = join(b.served, '13/objects-asan-0');
    await job.script('pack', job.dir, out, '--keep');
    expect(await inTar(out)).not.toContain('ccache.conf');
  });

  it("refuses a donor off a pull request: main's caches hold only main's own work", async () => {
    using b = await bench('push');
    const job = b.job('main');
    const refused = await job.attempt('fetch', job.dir, 'objects-tidy-*');
    expect(refused.code).not.toBe(0);
    expect(refused.stderr).toContain("only a pull request's run takes a donor's files");
    const part = await job.attempt('take', job.dir, 'part-asan', '1/2');
    expect(part.stderr).toContain("only a pull request's run takes a donor's files");
  });

  it('gives to a branch of bin/dev remote, whose workflow saves no cache', async () => {
    using b = await bench('push', 'refs/heads/remote/feat/a');
    const job = b.job('taker');
    expect((await job.attempt('fetch', job.dir, 'objects-dev-clang')).code).toBe(0);
    const { jobs, permissions } = Bun.YAML.parse(
      await Bun.file(`${REPO_ROOT}/.github/workflows/remote.yml`).text(),
    ) as { jobs: { run: { steps: { uses?: string }[] } }; permissions: Record<string, string> };
    const caches = jobs.run.steps.flatMap(({ uses = '' }) => (uses.includes('/cache') ? uses : []));
    expect(caches.length).toBeGreaterThan(0);
    for (const uses of caches) expect(uses).toStartWith('actions/cache/restore@');
    expect(permissions).toEqual({ contents: 'read', actions: 'read' });
  });

  it("lays the parts the run's other jobs made, and leaves them to those to hand on", async () => {
    using b = await bench();
    for (const n of [2, 3]) {
      const giver = b.job(`giver${n}`);
      await giver.script('fetch', giver.dir, 'objects-asan-*');
      await giver.write(result(`part ${n}`), 'compiled');
      await giver.script('pack', giver.dir, join(b.served, `20/part-asan-${n}`), '--own');
    }
    const job = b.job('taker');
    await job.script('fetch', job.dir, 'objects-asan-*');
    await job.write(result('part 1'), 'compiled here');
    const said = await job.script('take', job.dir, 'part-asan', '1/3');
    expect(said).toContain('part-asan-2: from run 20');
    expect(said).not.toContain('::warning::');
    expect(await job.read(result('part 2'))).toBe('compiled');
    expect(await job.read(result('part 3'))).toBe('compiled');
    // Used by this job's build, as ccache marks a hit.
    touch(join(job.dir, result('part 2')));
    const out = join(b.served, '21/objects-asan-0');
    await job.script('pack', job.dir, out);
    expect(await inTar(out)).toEqual([result('part 1')]);
  });

  it('goes on without a part that does not come, and says that it compiles it', async () => {
    using b = await bench();
    const job = b.job('taker');
    await job.script('fetch', job.dir, 'objects-asan-*');
    const said = await job.script('take', job.dir, 'part-asan', '2/2', '--wait', '0');
    expect(said).toContain('::warning::part-asan-1: not there after 0 s');
  });

  it('says so of a part that is listed and cannot be downloaded or unpacked', async () => {
    using b = await bench();
    await Bun.write(join(b.served, '20/part-asan-1/added.tar'), 'not a tar');
    await Bun.write(join(b.served, '20/part-asan-2/added.tar'), 'whole');
    await Bun.write(join(b.served, '20/part-asan-2.refused'), '');
    // A job that compiled nothing hands on an archive with nothing in it, which is no failure.
    const giver = b.job('giver3');
    await giver.script('fetch', giver.dir, 'objects-asan-*');
    await giver.script('pack', giver.dir, join(b.served, '20/part-asan-3'));
    const job = b.job('taker');
    await job.script('fetch', job.dir, 'objects-asan-*');
    const said = await job.script('take', job.dir, 'part-asan', '4/4', '--wait', '0');
    expect(said).toContain('::warning::part-asan-1, part-asan-2: not there after 0 s');
  });

  it('takes every artifact a pattern names, and goes on past a damaged one', async () => {
    using b = await bench();
    const giver = b.job('giver');
    await giver.script('fetch', giver.dir, 'objects-tidy-*');
    await giver.write(verdict('own'), 'clean');
    await giver.script('pack', giver.dir, join(b.served, '12/objects-tidy-1'));
    await Bun.write(join(b.served, '12/objects-tidy-0/added.tar'), 'not a tar');
    const job = b.job('taker');
    const said = await job.script('fetch', job.dir, 'objects-tidy-*');
    expect(said).toContain('::warning::objects-tidy-0');
    expect(said).toContain('objects-tidy-1: from run 12');
    expect(await job.read(verdict('own'))).toBe('clean');
  });
});
