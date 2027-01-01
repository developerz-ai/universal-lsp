import { describe, expect, it } from 'bun:test';
import { chmodSync } from 'node:fs';
import { basename, join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { fixture } from '../lib/fixture.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { fetchedDir, loadManifest } from '../qa/corpus-manifest.ts';
import {
  ANSWERS,
  INDEX,
  judge,
  PINS,
  type Pins,
  PROJECT,
  repin,
  toolchainOf,
} from './answer-cost.ts';

// ulsp 1.4.0 and 1.5.1 as published, asked on ripgrep, counted on 2026-12-28.
const before = { 'impact Searcher': 104_610_000, 'relations GlobSet': 65_500_000 };
const after = { 'impact Searcher': 119_170_000, 'relations GlobSet': 64_980_000 };
const pins: Pins = repin('gcc 15.2.0', before, 'test');
const verdicts = (metrics: Record<string, number>) =>
  judge(metrics, pins).map((row) => [row.metric, row.verdict]);

describe('answer cost', () => {
  it('fails the impact of 1.5, which the pin on its time had room for', () => {
    expect(verdicts(after)).toEqual([
      ['impact Searcher', 'regressed'],
      ['relations GlobSet', 'ok'],
    ]);
  });

  it('holds the index closer than an answer, which no clock of a runner can', () => {
    const index = repin('gcc 15.2.0', { init: 8_532_000_000 }, 'test');
    const verdict = (init: number) => judge({ init }, index)[0]?.verdict;
    expect(verdict(8_535_000_000)).toBe('ok');
    expect(verdict(9_100_000_000)).toBe('regressed'); // 6.7%
  });

  it('has no pass for a question without a pin, or a pin without a question', () => {
    expect(verdicts({ ...before, 'explore Glob': 5 })).toContainEqual([
      'explore Glob',
      'no baseline',
    ]);
    expect(verdicts({ 'impact Searcher': 104_610_000 })).toContainEqual([
      'relations GlobSet',
      'missing',
    ]);
  });

  it('knows the compiler a binary was made with, and refuses one that says none', () => {
    const dump = (...lines: string[]) =>
      `\nString dump of section '.comment':\n${lines.map((l) => `  [    26]  ${l}\n`).join('')}`;
    expect(
      toolchainOf(dump('mold 2.40.4 (compatible with GNU ld)', 'GCC: (Ubuntu 15.2.0-4) 15.2.0')),
    ).toBe('gcc 15.2.0');
    expect(
      toolchainOf(dump('Ubuntu clang version 21.1.2', 'GCC: (Ubuntu 15.2.0-4ubuntu4) 15.2.0')),
    ).toBe('clang 21.1.2, gcc 15.2.0');
    expect(() => toolchainOf(dump('Linker: LLD 21.1.2'))).toThrow('names no compiler');
  });

  /** The script on a binary of another compiler, with or without GitHub's mark. */
  async function elsewhere(ci: string) {
    const project = (await loadManifest()).repos.find(({ name }) => name === PROJECT);
    if (!project) throw new Error(`the manifest has no ${PROJECT}`);
    const fetched = fetchedDir('corpus', project);
    const said = ANSWERS.map(({ args, answer: { field, key, value } }) => {
      const json = JSON.stringify({ data: { [field]: key ? [{ [key]: value }] : value } });
      return [args.join(' '), `echo '${json}' ;;`];
    });
    said.push(['init --no-marker', `echo '{"data":{"index":{"files":145}}}' ;;`]);
    const fx = await fixture({
      ulsp: `#!/bin/sh
case "$1 $2" in
${said.map(([asked, echo]) => `"${asked}") ${echo}`).join('\n')}
esac
`,
      'bin/readelf': "#!/bin/sh\necho '  [     0]  GCC: (Elsewhere) 9.9.9'\n",
      'bin/valgrind': `#!/bin/sh
echo "==1== Collected : 1000" >&2
case "$*" in
${said.map(([asked, echo]) => `*"ulsp ${asked} "*) ${echo}`).join('\n')}
esac
`,
      [`${fetched}/.complete`]: `${basename(fetched)}\n`, // as if it were there: no download
    });
    for (const file of ['ulsp', 'bin/readelf', 'bin/valgrind'])
      chmodSync(join(fx.root, file), 0o755);
    try {
      return await run(
        ['bun', 'run', `${REPO_ROOT}/scripts/perf/answer-cost.ts`, join(fx.root, 'ulsp')],
        REPO_ROOT,
        {
          ...process.env,
          PATH: `${fx.root}/bin:${process.env.PATH}`,
          GITHUB_ACTIONS: ci,
          ULSP_CORPUS_DIR: join(fx.root, 'corpus'),
        },
      );
    } finally {
      fx.dispose();
    }
  }

  it.skipIf(process.platform !== 'linux')(
    'compares nothing with the pins of another compiler: said here, and no pass in CI',
    async () => {
      const [here, ci] = await Promise.all([elsewhere(''), elsewhere('true')]);
      expect(here).toMatchObject({ code: 0, stderr: '' });
      expect(here.stdout).toContain('not compared here');
      expect(ci.code).toBe(1);
      expect(ci.stderr).toContain(`nothing was compared against ${PINS}.`);
      const block = JSON.parse(ci.stderr.slice(ci.stderr.indexOf('\n{')));
      expect(block.toolchain).toBe('gcc 9.9.9');
      expect(Object.keys(block.metrics)).toEqual([
        INDEX,
        ...ANSWERS.map(({ args }) => args.join(' ')),
      ]);
    },
    30_000,
  );
});
