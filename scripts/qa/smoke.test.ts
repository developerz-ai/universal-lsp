import { describe, expect, it } from 'bun:test';

import {
  type CorpusRepo,
  type Manifest,
  peeledCommit,
  tarballUrl,
  validateManifest,
} from './corpus-manifest.ts';
import {
  answered,
  baselineKey,
  capList,
  evaluate,
  type SmokeBaseline,
  type SmokeBaselines,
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

const verdicts = (m: SmokeMeasure) =>
  Object.fromEntries(evaluate(m).map((c) => [c.name, c.verdict]));

describe('smoke checks', () => {
  it('passes a healthy run', () => {
    expect(evaluate(good()).filter((c) => c.verdict !== 'pass')).toEqual([]);
  });

  const seeded = (): SmokeBaseline => ({
    pin: 'v1@bb8c2a64981d',
    indexMs: 1051,
    rssMib: 133,
    indexToSource: 2.46,
    samples: [],
  });

  const check = (m: SmokeMeasure, name: string, b?: SmokeBaseline) =>
    evaluate(m, b).find((c) => c.name.startsWith(name))?.verdict;

  it('grades pinned perf metrics against their baseline', () => {
    const m = good();
    m.init.ms = 1051;
    m.init.rssKib = 133 * 1024;
    m.init.data = {
      ...m.init.data,
      checkpoint_bytes: Math.round(2.46 * 400_000),
    };
    expect(check(m, 'full index', seeded())).toBe('pass');
    expect(check(m, 'init peak RSS', seeded())).toBe('pass');
    expect(check(m, 'on-disk index', seeded())).toBe('pass');
  });

  it('fails a regression beyond +10% of the baseline', () => {
    const m = good();
    const b = seeded();
    m.init.ms = b.indexMs * 1.2;
    m.init.rssKib = b.rssMib * 1.2 * 1024;
    m.init.data = {
      ...m.init.data,
      checkpoint_bytes: Math.round(b.indexToSource * 1.2 * 400_000),
    };
    expect(check(m, 'full index', b)).toBe('fail');
    expect(check(m, 'init peak RSS', b)).toBe('fail');
    expect(check(m, 'on-disk index', b)).toBe('fail');
  });

  it('fails baseline regressions even when the absolute targets are met', () => {
    const m = good();
    const b: SmokeBaseline = {
      pin: 'test',
      indexMs: 500,
      rssMib: 32,
      indexToSource: 0.25,
      samples: [],
    };
    m.init.ms = 700;
    m.init.rssKib = 43 * 1024;
    m.init.data = { ...m.init.data, checkpoint_bytes: 112_000 };
    expect(check(m, 'full index', b)).toBe('fail');
    expect(check(m, 'init peak RSS', b)).toBe('fail');
    expect(check(m, 'on-disk index', b)).toBe('fail');
  });

  it('explains which baseline graded a failed check', () => {
    const m = good();
    m.init.ms = seeded().indexMs * 1.2;
    const c = evaluate(m, seeded()).find((x) => x.name.startsWith('full index'));
    expect(c?.detail).toContain('v1@bb8c2a64981d');
    expect(c?.detail).toContain('1051');
  });

  it('falls back to the spec target when no baseline matches', () => {
    const m = good();
    m.init.ms = 1200;
    expect(check(m, 'full index')).toBe('fail');
    const other = good();
    other.sampleProblems = ['symbol #a: crashed: SIG11'];
    expect(check(other, 'no crash, exit codes match', seeded())).toBe('fail');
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

  it('has a smoke baseline for every nightly repo and pin', async () => {
    const m = (await Bun.file(
      `${import.meta.dir}/../../tests/corpus/manifest.json`,
    ).json()) as Manifest;
    const baselines = (await Bun.file(
      `${import.meta.dir}/smoke-baselines.json`,
    ).json()) as SmokeBaselines;
    const nightly = m.repos.filter((r) => r.nightly);
    expect(nightly.length).toBeGreaterThanOrEqual(2);
    for (const r of nightly) {
      expect(r.commit, `commit for ${r.name}`).toBeTruthy();
      const key = baselineKey(r.name, r.commit as string);
      expect(baselines[key], `baseline for ${key}`).toBeDefined();
      expect(baselines[key]?.pin, `pin for ${key}`).toContain((r.commit as string).slice(0, 12));
    }
  });
});

describe('capList', () => {
  it('keeps the first few and counts the rest', () => {
    expect(capList(['a', 'b', 'c'], 2)).toBe('a; b (+1 more)');
    expect(capList(['a'], 2)).toBe('a');
    expect(capList(['x'.repeat(400)], 1)).toHaveLength(301);
  });
});
