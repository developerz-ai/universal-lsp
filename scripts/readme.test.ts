import { describe, expect, it } from 'bun:test';
import { existsSync, readdirSync } from 'node:fs';

import { REPO_ROOT } from './lib/git.ts';

/**
 * The README is the first thing a visitor reads and the last thing anyone
 * re-reads. The claims in it that a change elsewhere can make false are pinned
 * here, to the thing that makes them true.
 */
const readme = await Bun.file(`${REPO_ROOT}/README.md`).text();

describe('README', () => {
  it('states the number of languages the binary actually ships', () => {
    const shipped = readdirSync(`${REPO_ROOT}/plugins`).filter((dir) =>
      existsSync(`${REPO_ROOT}/plugins/${dir}/plugin.lua`),
    ).length;
    const claims = [...readme.matchAll(/languages-(\d+)-|\b(\d+) languages\b/g)].map((m) =>
      Number(m[1] ?? m[2]),
    );
    expect(claims.length).toBeGreaterThanOrEqual(3);
    expect(claims.filter((n) => n !== shipped)).toEqual([]);
  });

  it('badges the two products separately: each release filter is a tag pattern release.yml runs on', async () => {
    const release = Bun.YAML.parse(
      await Bun.file(`${REPO_ROOT}/.github/workflows/release.yml`).text(),
    ) as { on: { push: { tags: string[] } } };
    const filters = [
      ...readme.matchAll(/github\/v\/release\/[\w-]+\/[\w-]+\?filter=([^&"]+)/g),
    ].map((m) => m[1] as string);
    expect(filters.sort()).toEqual([...release.on.push.tags].sort());
  });

  it('carries a badge for CI, the container image and both licenses', () => {
    for (const fragment of [
      'actions/workflows/ci.yml/badge.svg',
      'pkgs/container/ulsp',
      'engine-Apache--2.0',
      'graph--lite-MIT',
    ]) {
      expect(readme).toContain(fragment);
    }
  });

  it('shows only verbs the CLI has, in its terminal transcript', async () => {
    const verbs = await Bun.file(`${REPO_ROOT}/docs/engine/cli.md`).text();
    const shown = [...readme.matchAll(/^\$ ulsp ([a-z-]+)/gm)].map((m) => m[1] as string);
    expect(shown.length).toBeGreaterThan(0);
    expect(shown.filter((verb) => !verbs.includes(`\`ulsp ${verb} `))).toEqual([]);
  });

  it('leads with install, the transcript, the numbers and the comparison, in that order', () => {
    const order = [
      '## Install',
      '## What it answers',
      '## Numbers',
      '## How it compares',
      '## Why',
    ];
    const at = order.map((heading) => readme.indexOf(`\n${heading}\n`));
    expect(at).not.toContain(-1);
    expect(at).toEqual([...at].sort((a, b) => a - b));
    expect(readme).toContain('docs/engine/performance.md');
  });
});
