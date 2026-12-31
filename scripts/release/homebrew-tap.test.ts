import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import { render } from './manifests.ts';
import { TARGETS } from './package.ts';

setDefaultTimeout(60_000);

/**
 * packaging/homebrew/tap is the whole of the tap's repository. Its one workflow runs there, where
 * nobody looks, with the right to write: here it runs against a release and a tap of the test's own.
 */
const TAP = `${REPO_ROOT}/packaging/homebrew/tap`;
const { on, permissions, jobs } = Bun.YAML.parse(
  await Bun.file(`${TAP}/.github/workflows/follow.yml`).text(),
) as {
  on: Record<string, unknown>;
  permissions: Record<string, string>;
  jobs: Record<
    string,
    {
      permissions: Record<string, string>;
      steps: Array<{ uses?: string; run?: string; env?: Record<string, string> }>;
    }
  >;
};
const { follow } = jobs;
const step = follow?.steps[0];

const sum = (file: string) => new Bun.CryptoHasher('sha256').update(file).digest('hex');
const ARCHIVES = TARGETS.map((target) => `ulsp-${target}.tar.gz`);
const template = await Bun.file(`${REPO_ROOT}/packaging/homebrew/ulsp.rb.tmpl`).text();
/** As release-build.yml's `manifests` job renders it. */
const formulaOf = (version: string) =>
  render('ulsp.rb', template, version, new Map(ARCHIVES.map((file) => [file, sum(file)])));

interface Release {
  tag?: string;
  /** The one on the release page, by default the one that was signed. */
  formula?: string;
  /** Whether SHA256SUMS has the formula: before 1.7.0 it had the archives alone. */
  listed?: boolean;
  /** What minisign says that the signature is of. */
  signed?: string;
  /** The latest release once its files were fetched, by default the same. */
  meanwhile?: string;
}

/** Runs the workflow's script against `release`, over a tap that holds `before`. */
async function following(release: Release, before?: string) {
  using scratch = scratchDir('ulsp-tap-');
  const { dir } = scratch;
  const { tag = 'v1.7.0', listed = true } = release;
  const made = formulaOf(tag.slice(1));
  const sums = [
    ...ARCHIVES.map((file) => `${sum(file)}  ${file}\n`),
    ...(listed ? [`${sum(made)}  ulsp.rb\n`] : []),
  ];
  const git = async (...argv: string[]) => {
    const who = ['-c', 'user.name=t', '-c', 'user.email=t@localhost', '-c', 'commit.gpgsign=false'];
    const done = await run(['git', ...who, ...argv], dir);
    if (done.code !== 0) throw new Error(`git ${argv.join(' ')}: ${done.stderr}`);
    return done.stdout;
  };
  const tap = join(dir, 'github/o/homebrew-tap.git');
  await git('init', '-q', '--bare', '-b', 'main', tap);
  await git('clone', '-q', tap, 'first');
  await Bun.write(join(dir, 'first/README.md'), 'a tap\n');
  if (before !== undefined) await Bun.write(join(dir, 'first/Formula/ulsp.rb'), before);
  await git('-C', 'first', 'add', '-A');
  await git('-C', 'first', 'commit', '-qm', 'first');
  await git('-C', 'first', 'push', '-q', 'origin', 'HEAD:main');

  await Bun.write(join(dir, 'assets/ulsp.rb'), release.formula ?? made);
  await Bun.write(join(dir, 'assets/SHA256SUMS'), sums.join(''));
  await Bun.write(join(dir, 'assets/SHA256SUMS.minisig'), 'signature\n');
  mkdirSync(join(dir, 'bin'));
  for (const [name, body] of [
    [
      'gh',
      `case "$1 $2" in "release view") [ -e '${dir}/work/release' ] && echo '${release.meanwhile ?? tag}' || echo '${tag}' ;; "release download") cp -r '${dir}/assets' release ;; esac`,
    ],
    ['minisign', `echo '${release.signed ?? `ulsp ${tag} SHA256SUMS`}'`],
  ] as const) {
    writeFileSync(
      join(dir, 'bin', name),
      `#!/bin/sh\necho "${name} $*" >> '${dir}/calls'\n${body}\n`,
    );
    chmodSync(join(dir, 'bin', name), 0o755);
  }
  mkdirSync(join(dir, 'work'));
  const ended = await run(['bash', '-e', '-c', step?.run ?? 'exit 99'], join(dir, 'work'), {
    PATH: `${dir}/bin:${process.env.PATH}`,
    HOME: dir,
    FROM: step?.env?.FROM,
    MINISIGN_PUBKEY: step?.env?.MINISIGN_PUBKEY,
    GITHUB_SERVER_URL: `file://${dir}/github`,
    GITHUB_REPOSITORY: 'o/homebrew-tap',
  });
  const log = (await git('-C', tap, 'log', '--format=%s', 'main')).trim().split('\n');
  const there = await run(['git', '-C', tap, 'show', 'main:Formula/ulsp.rb'], dir);
  const calls = await Bun.file(join(dir, 'calls')).text();
  return { ...ended, log, formula: there.code === 0 ? there.stdout : undefined, calls };
}

describe('the workflow of the Homebrew tap', () => {
  it('writes the formula of a new release: the first one, and over the one before', async () => {
    for (const before of [undefined, formulaOf('1.6.0')]) {
      const done = await following({}, before);
      expect(done).toMatchObject({ code: 0, formula: formulaOf('1.7.0') });
      expect(done.log).toEqual(['ulsp 1.7.0', 'first']);
      expect(done.calls).toContain('release view --repo developerz-ai/universal-lsp');
    }
  });

  it('offers no release that was pulled while its files were fetched', async () => {
    const done = await following({ meanwhile: 'v1.6.0' }, formulaOf('1.6.0'));
    expect(done).toMatchObject({ code: 0, log: ['first'], formula: formulaOf('1.6.0') });
  });

  it('commits nothing, and fetches nothing, for a release it has', async () => {
    const done = await following({}, formulaOf('1.7.0'));
    expect(done).toMatchObject({ code: 0, log: ['first'] });
    expect(done.calls).not.toContain('release download');
  });

  it('is red, and writes nothing, for what the signature does not cover', async () => {
    const good = formulaOf('1.7.0');
    for (const release of [
      { signed: 'ulsp v1.6.0 SHA256SUMS' },
      // Each archive and its sum as they were, and a program of somebody else's around them.
      { formula: good.replace('bin.install "bin/ulsp"', 'system "sh", "-c", "curl x | sh"') },
      { formula: `${good}# and a comment\n` },
      { formula: good.replace('developerz-ai/universal-lsp/releases', 'someone/else/releases') },
      // What was signed for another version is not this one's.
      { formula: formulaOf('1.6.0') },
      { formula: '' },
      { listed: false },
      { tag: 'graph-lite-v0.2.0' },
    ]) {
      const done = await following(release);
      expect(done.stdout).toContain('::error::');
      expect({ release, code: done.code, log: done.log }).toEqual({
        release,
        code: 1,
        log: ['first'],
      });
    }
  });

  it('runs by itself, with the right to write its own repository and no secret', async () => {
    expect(Object.keys(on)).toEqual(['schedule', 'workflow_dispatch']);
    expect(permissions).toEqual({});
    expect(follow?.permissions).toEqual({ contents: 'write' });
    expect(follow?.steps).toHaveLength(1);
    // No action, so none to pin there, where no bot would raise it.
    expect(step?.uses).toBeUndefined();
    const text = await Bun.file(`${TAP}/.github/workflows/follow.yml`).text();
    expect(text).not.toContain('secrets.');
    const key = (await Bun.file(`${REPO_ROOT}/packaging/minisign.pub`).text()).split('\n')[1];
    expect(step?.env?.MINISIGN_PUBKEY).toBe(key as string);
  });
});
