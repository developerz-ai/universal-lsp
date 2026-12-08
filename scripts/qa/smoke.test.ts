import { describe, expect, it } from 'bun:test';
import { existsSync, readdirSync } from 'node:fs';
import { join } from 'node:path';

import {
  type CorpusRepo,
  type Manifest,
  peeledCommit,
  tarballUrl,
  validateManifest,
} from './corpus-manifest.ts';
import { REPO_ROOT } from './lib/paths.ts';
import type { SmokeReport } from './smoke.ts';
import {
  answered,
  BASELINES,
  type BaselineRepo,
  capList,
  evaluate,
  type SmokeMeasure,
  statusGaps,
} from './smoke-checks.ts';

const good = (): SmokeMeasure => ({
  census: { python: { files: 10, loc: 10_000, bytes: 400_000 } },
  init: {
    ms: 500,
    rssKib: 32 * 1024,
    data: { index: { files: 10, symbols: 80 }, changed: 10, parsed: 10, checkpoint_bytes: 100_000 },
    problem: null,
  },
  status: { data: { index: { edges: 5, languages: {}, parse_errors: 0 } }, problem: null },
  noopSync: { ms: 50, changed: 0, problem: null },
  editSync: { ms: 80, changed: 1, problem: null },
  queries: [
    { verb: 'search', args: ['x'], ms: 40, nonEmpty: true, mayBeEmpty: false, problem: null },
  ],
  sampleProblems: [],
});

const verdicts = (m: SmokeMeasure, repo?: BaselineRepo) =>
  Object.fromEntries(evaluate(m, repo).map((c) => [c.name, c.verdict]));

/** The three checks that the spec's absolute macro budgets used to fail in CI. */
const MACRO = ['full index', 'init peak RSS', 'on-disk index'] as const;

const OLD_INDEX_FLOOR_MS = 1000;

const macroVerdicts = (m: SmokeMeasure, repo?: BaselineRepo) => {
  const all = verdicts(m, repo);
  return Object.fromEntries(
    Object.entries(all).filter(([name]) => MACRO.some((prefix) => name.startsWith(prefix))),
  );
};

/**
 * A real smoke report from `bin/qa smoke <repo>`, written to tmp/qa/<date>/
 * (gitignored). Unlike a hand-built fixture this tracks the measurements the
 * baseline pins come from, so a stale pin cannot stay green while the corpus smoke
 * fails. CI runs the smoke in the workflow before this test.
 */
const releaseMeasure = async (repo: BaselineRepo): Promise<SmokeMeasure> => {
  const dir = join(REPO_ROOT, 'tmp/qa');
  if (!existsSync(dir)) throw new Error(`no smoke report for ${repo} under ${dir}`);
  const dates = readdirSync(dir, { withFileTypes: true })
    .filter((entry) => entry.isDirectory())
    .map((entry) => entry.name)
    .sort()
    .reverse();
  for (const date of dates) {
    const path = join(dir, date, `smoke-${repo}.json`);
    if (existsSync(path)) {
      return (JSON.parse(await Bun.file(path).text()) as SmokeReport).measure;
    }
  }
  throw new Error(`no smoke report for ${repo} under ${dir}`);
};

describe('smoke checks', () => {
  it('passes a healthy run', () => {
    expect(evaluate(good()).filter((c) => c.verdict !== 'pass')).toEqual([]);
  });

  it('fails on a crash anywhere, including sampling', () => {
    const m = good();
    m.sampleProblems = ['symbol #a: crashed: SIG11'];
    expect(verdicts(m)['no crash, exit codes match']).toBe('fail');
  });

  it('scales the index budget by LOC with a floor', () => {
    const m = good();
    m.init.ms = 1200; // 10k LOC → 80 ms scaled, 1 s floor
    expect(evaluate(m).find((c) => c.name.startsWith('full index'))?.verdict).toBe('fail');
  });

  it('holds sync to its change count and budget', () => {
    const m = good();
    m.noopSync.changed = 2;
    m.editSync.ms = 900;
    const v = evaluate(m)
      .filter((c) => c.verdict === 'fail')
      .map((c) => c.name);
    expect(v.some((n) => n.startsWith('no-op sync'))).toBe(true);
    expect(v.some((n) => n.startsWith('one-file edit'))).toBe(true);
  });

  it('reports what status does not expose as a gap, not a pass', () => {
    expect(statusGaps({ index: { files: 1 } })).toEqual([
      'edges',
      'per-language counts',
      'parse error counts',
    ]);
    const m = good();
    m.status.data = { index: {} };
    expect(verdicts(m)['status reports edges + per-language parse errors']).toBe('gap');
  });

  it('accepts an empty path but not an empty search', () => {
    const m = good();
    m.queries.push({
      verb: 'path',
      args: [],
      ms: 1,
      nonEmpty: false,
      mayBeEmpty: true,
      problem: null,
    });
    expect(verdicts(m)['query answers non-empty']).toBe('pass');
    m.queries.push({
      verb: 'search',
      args: ['y'],
      ms: 1,
      nonEmpty: false,
      mayBeEmpty: false,
      problem: null,
    });
    expect(verdicts(m)['query answers non-empty']).toBe('fail');
  });

  it('knows what a non-empty answer is per verb', () => {
    expect(answered('search', { hits: [{}] })).toBe(true);
    expect(answered('relations', { incoming: [], outgoing: [] })).toBe(false);
    expect(answered('impact', { dependents: [{}] })).toBe(true);
    expect(answered('path', { found: false })).toBe(false);
  });
});

describe('corpus manifest', () => {
  const sha = 'a'.repeat(40);
  const h = 'b'.repeat(64);
  const base = (): Manifest => ({
    repos: [
      {
        name: 'x',
        url: 'https://github.com/o/x',
        tag: 'v1',
        commit: sha,
        sha256: h,
        languages: ['go'],
      },
      { name: 'me', self: true, languages: ['cpp'] },
      { name: 'sib', local: '../sib', languages: ['ruby'] },
    ],
  });

  it('accepts the three row shapes', () => {
    expect(validateManifest(base())).toEqual([]);
  });

  it('rejects unpinned rows unless pinning', () => {
    const m = base();
    (m.repos[0] as CorpusRepo).commit = '';
    expect(validateManifest(m).join()).toContain('40-hex');
    expect(validateManifest(m, true)).toEqual([]);
  });

  it('rejects personal paths, ambiguous shapes and duplicates', () => {
    const m = base();
    (m.repos[2] as CorpusRepo).local = '/home/someone/sib';
    m.repos.push({ name: 'x', self: true, local: '../y', languages: ['c'] });
    const errs = validateManifest(m).join('\n');
    expect(errs).toContain('no personal paths');
    expect(errs).toContain('exactly one of');
    expect(errs).toContain('duplicate');
  });

  it('only fetched rows run nightly', () => {
    const m = base();
    (m.repos[2] as CorpusRepo).nightly = true;
    expect(validateManifest(m).join()).toContain('nightly');
  });

  it('builds the tarball URL and peels annotated tags', () => {
    expect(tarballUrl(base().repos[0] as CorpusRepo)).toBe(
      `https://codeload.github.com/o/x/tar.gz/${sha}`,
    );
    const ls = `1111\trefs/tags/v1\n2222\trefs/tags/v1^{}\n`;
    expect(peeledCommit(ls, 'v1')).toBe('2222');
    expect(peeledCommit('3333\trefs/tags/v2\n', 'v2')).toBe('3333');
    expect(peeledCommit('', 'v3')).toBeNull();
  });
});

describe('the pinned manifest', () => {
  it('is valid and names at least two nightly repos', async () => {
    const m = (await Bun.file(
      `${import.meta.dir}/../../tests/corpus/manifest.json`,
    ).json()) as Manifest;
    expect(validateManifest(m)).toEqual([]);
    expect(m.repos.filter((r) => r.nightly).length).toBeGreaterThanOrEqual(2);
  });
});

describe('nightly release-smoke measurements', () => {
  for (const repo of ['fastapi', 'ripgrep'] as const) {
    it(`passes ${repo}'s five nightly checks against its baseline`, async () => {
      const v = macroVerdicts(await releaseMeasure(repo), repo);
      expect(Object.keys(v)).toHaveLength(3);
      expect(Object.values(v)).toEqual(['pass', 'pass', 'pass']);
    });

    it(`pins ${repo}'s nightly measurements as failures under the old spec budgets`, async () => {
      const m = await releaseMeasure(repo);
      const v = macroVerdicts(m);
      expect(Object.keys(v)).toHaveLength(3);
      // RSS 64 MiB and index 0.5× source are absolute and fail for both repos;
      // the 8 s/MLOC index floor only fails for the slower corpus copy.
      const names = Object.keys(v);
      expect(names[0]).toMatch(/^full index ≤ \d+ ms \(8 s\/MLOC\)$/);
      expect(names[1]).toMatch(/^init peak RSS ≤ \d+ MiB$/);
      expect(names[2]).toBe('on-disk index ≤ 0.5× source');
      const sourceBytes = Object.values(m.census).reduce((s, c) => s + c.bytes, 0);
      const bytes = m.init.data?.checkpoint_bytes;
      expect(typeof bytes).toBe('number');
      expect(Object.values(v)).toEqual([
        m.init.ms > OLD_INDEX_FLOOR_MS ? 'fail' : 'pass',
        m.init.rssKib === null || m.init.rssKib / 1024 > 64 ? 'fail' : 'pass',
        typeof bytes !== 'number' || bytes > 0.5 * sourceBytes ? 'fail' : 'pass',
      ]);
    });

    it(`fails ${repo}'s gated checks past baseline * (1 + tolerance)`, () => {
      const pin = BASELINES[repo];
      const m = good();
      m.init.ms = pin.indexMs * (1 + pin.tolerance + 0.01);
      m.init.rssKib = pin.rssMib * (1 + pin.tolerance + 0.01) * 1024;
      m.init.data = {
        ...(m.init.data as Record<string, unknown>),
        checkpoint_bytes:
          m.census[Object.keys(m.census)[0] ?? ''].bytes *
          pin.indexToSource *
          (1 + pin.tolerance + 0.01),
      };
      const v = macroVerdicts(m, repo);
      expect(Object.keys(v)).toHaveLength(3);
      expect(Object.values(v)).toEqual(['fail', 'fail', 'fail']);
    });
  }
});

describe('capList', () => {
  it('keeps the first few and counts the rest', () => {
    expect(capList(['a', 'b', 'c'], 2)).toBe('a; b (+1 more)');
    expect(capList(['a'], 2)).toBe('a');
    expect(capList(['x'.repeat(400)], 1)).toHaveLength(301);
  });
});
