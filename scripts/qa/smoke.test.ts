import { describe, expect, it } from 'bun:test';
import type { Baseline } from '../perf/gate.ts';
import {
  type CorpusRepo,
  type Manifest,
  peeledCommit,
  tarballUrl,
  validateManifest,
} from './corpus-manifest.ts';
import { smokeBaselineFile } from './smoke.ts';
import {
  agreed,
  answered,
  capList,
  evaluate,
  impactProbeProblem,
  parseSmokeBaseline,
  type SmokeMeasure,
  samplesOf,
  smokeCorpus,
  statusGaps,
} from './smoke-checks.ts';

const good = (): SmokeMeasure => ({
  census: { python: { files: 10, loc: 10_000, bytes: 400_000 } },
  init: {
    ...samplesOf([{ ms: 500, cpuMs: 900 }]),
    rssKib: 32 * 1024,
    data: {
      index: { files: 10, symbols: 80, unparsed: 0, failed: 0 },
      changed: 10,
      parsed: 10,
      checkpoint_bytes: 100_000,
    },
    problem: null,
  },
  status: { data: { index: { edges: 5, languages: {}, parse_errors: 0 } }, problem: null },
  noopSync: { ...samplesOf([{ ms: 50, cpuMs: 40 }]), changed: 0, problem: null },
  editSync: { ...samplesOf([{ ms: 80, cpuMs: 70 }]), changed: 1, problem: null },
  cpu: 'test cpu',
  queries: [
    { verb: 'search', args: ['x'], ms: 40, nonEmpty: true, mayBeEmpty: false, problem: null },
  ],
  sampleProblems: [],
  impactProblem: null,
});

const verdicts = (m: SmokeMeasure) =>
  Object.fromEntries(evaluate(m).map((c) => [c.name, c.verdict]));

describe('smoke checks', () => {
  it('passes a healthy run', () => {
    expect(evaluate(good()).filter((c) => c.verdict !== 'pass')).toEqual([]);
  });

  it('fails on a crash anywhere, including sampling', () => {
    const m = good();
    m.sampleProblems = ['symbol #a: crashed: SIG11'];
    expect(verdicts(m)['no crash, exit codes match']).toBe('fail');
  });

  it('takes the share of unparsed files from the engine, not from what has no grammar', () => {
    const m = good();
    const share = () => evaluate(m).find((c) => c.name.startsWith('unparsed share'));
    // Four manifests are read as text: indexed, never parsed, and nothing is wrong.
    m.init.data = { index: { files: 10, symbols: 80, unparsed: 0, failed: 0 }, parsed: 6 };
    expect(share()?.verdict).toBe('pass');
    for (const lost of [
      { unparsed: 1, failed: 0 },
      { unparsed: 0, failed: 1 },
    ]) {
      m.init.data = { index: { files: 10, symbols: 80, ...lost }, parsed: 10 };
      expect(share()?.verdict).toBe('fail');
      expect(share()?.detail).toBe('1 of 10 (10.0%)');
    }
    m.init.data = { index: { files: 10, symbols: 80 }, parsed: 10 };
    expect(share()?.verdict).toBe('fail');
    expect(share()?.detail).toContain('not reported');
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

  // Run 48412427912 read 567 ms for one fastapi edit sync, with every query normal;
  // 48861727984 ran on a machine 1.4x slower at everything. A median drops the first
  // and must still fail the second.
  it('gates the median: one stalled sample passes, a machine slow throughout fails', () => {
    const edit = (wall: number[]) => {
      const m = good();
      const runs = wall.map((ms) => ({ ms, cpuMs: 150 }));
      m.editSync = { ...samplesOf(runs), changed: 1, problem: null };
      const c = evaluate(m).find((x) => x.name.startsWith('one-file edit'));
      if (!c) throw new Error('no edit check');
      return c;
    };
    expect(edit([204, 567, 210]).verdict).toBe('pass');
    expect(edit([204, 567, 210]).detail).toContain('median of 3: 204 567 210; cpu 150 150 150');
    expect(edit([314, 320, 309]).verdict).toBe('fail');
  });

  it('holds every sample to the change count, not only the last', () => {
    expect(agreed([1, 1, 1], 1)).toBe(1);
    expect(agreed([1, 2, 1], 1)).toBe(2);
    expect(agreed([1, null, 1], 1)).toBeNull();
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

  it('accepts empty sampled graph queries but still requires a proven impact', () => {
    const m = good();
    for (const verb of ['path', 'impact', 'relations']) {
      m.queries.push({ verb, args: [], ms: 1, nonEmpty: false, mayBeEmpty: true, problem: null });
    }
    expect(verdicts(m)['query answers non-empty']).toBe('pass');
    expect(verdicts(m)['default impact follows proven dependents']).toBe('pass');
    m.impactProblem = 'no proven dependent';
    expect(verdicts(m)['default impact follows proven dependents']).toBe('fail');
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

  it('expects the fixture’s proven dependent and an omitted guess on default impact', () => {
    const proven = { name: 'proven', heuristic: false };
    expect(impactProbeProblem({ dependents: [proven], uncertain: 1 })).toBeNull();
    expect(impactProbeProblem({ dependents: [], uncertain: 1 })).toContain('proven');
    expect(
      impactProbeProblem({
        dependents: [proven, { name: 'guessed', heuristic: true }],
        uncertain: 0,
      }),
    ).toContain('proven');
    expect(impactProbeProblem({ dependents: [proven], uncertain: 0 })).toContain(
      'one omitted guess',
    );
  });

  it('knows what a non-empty answer is per verb', () => {
    expect(answered('search', { hits: [{}] })).toBe(true);
    expect(answered('relations', { incoming: [], outgoing: [] })).toBe(false);
    expect(answered('impact', { dependents: [{}] })).toBe(true);
    expect(answered('path', { found: false })).toBe(false);
  });
});

describe('smoke baselines', () => {
  // good(): 10k LOC → 1 s index budget, 64 MiB RSS budget, 0.5× ratio budget.
  const pinned = (index = 1300): Baseline => ({
    corpus: 'x v1@abc',
    box: 'test',
    metrics: {
      index_ms: { value: index, tolerance: 0.5, better: 'lower' },
      init_rss_mib: { value: 139, tolerance: 0.15, better: 'lower' },
      index_to_source: { value: 2.456, tolerance: 0.05, better: 'lower' },
    },
  });
  const unmet = (): SmokeMeasure => {
    const m = good();
    m.init.ms = 1342;
    m.init.rssKib = 133 * 1024;
    m.init.data = { ...(m.init.data as object), checkpoint_bytes: 982_400 };
    return m;
  };
  const check = (m: SmokeMeasure, prefix: string, b: Baseline | null) => {
    const c = evaluate(m, b).find((x) => x.name.startsWith(prefix));
    if (!c) throw new Error(`no check ${prefix}`);
    return c;
  };

  it('fails an unmet spec budget when the corpus has no baseline', () => {
    for (const prefix of ['full index', 'init peak RSS', 'on-disk index']) {
      expect(check(unmet(), prefix, null).verdict).toBe('fail');
    }
  });

  it('grades a pinned corpus against its baseline, naming the unmet budget', () => {
    for (const prefix of ['full index', 'init peak RSS', 'on-disk index']) {
      const c = check(unmet(), prefix, pinned());
      expect(c.verdict).toBe('pass');
      expect(c.detail).toContain('missed');
      expect(c.detail).toContain('not a ceiling yet');
      expect(c.detail).toContain('x v1@abc');
    }
  });

  it('says a run met the budget even when the pin is not a ceiling yet', () => {
    const m = good();
    m.init.ms = 950; // within the 1 s budget; the 1290 ms pin is over it
    const c = check(m, 'full index', pinned(1290));
    expect(c.verdict).toBe('pass');
    expect(c.detail).toContain('spec ≤ 1000 ms met');
    expect(c.detail).toContain('not a ceiling yet');
    expect(c.detail).not.toContain('missed');
  });

  it('fails a pinned metric the run did not report, and gaps an unpinned one', () => {
    const m = good();
    m.init.rssKib = null;
    m.init.data = { index: { files: 10, symbols: 80 }, changed: 10, parsed: 10 };
    for (const prefix of ['init peak RSS', 'on-disk index']) {
      const c = check(m, prefix, pinned());
      expect(c.verdict).toBe('fail');
      expect(c.detail).toContain('not reported');
      expect(check(m, prefix, null).verdict).toBe('gap');
    }
  });

  it('fails a pinned index ratio over zero source bytes, and gaps an unpinned one', () => {
    const m = good();
    m.census = { python: { files: 10, loc: 10_000, bytes: 0 } };
    const c = check(m, 'on-disk index', pinned());
    expect(c.verdict).toBe('fail');
    expect(c.detail).toContain('0 source bytes');
    expect(check(m, 'on-disk index', null).verdict).toBe('gap');
  });

  it('fails a regression past the pinned tolerance', () => {
    const m = unmet();
    m.init.ms = 1300 * 1.6;
    m.init.rssKib = 139 * 1.2 * 1024;
    m.init.data = { ...(m.init.data as object), checkpoint_bytes: 2.456 * 1.1 * 400_000 };
    for (const prefix of ['full index', 'init peak RSS', 'on-disk index']) {
      const c = check(m, prefix, pinned());
      expect(c.verdict).toBe('fail');
      expect(c.detail).toContain('regressed');
    }
  });

  it('holds a budget the pin meets as a hard ceiling, inside the tolerance too', () => {
    const m = good();
    m.init.ms = 1100; // +22% of 900: within ±50%, but over the 1 s budget 900 meets
    const c = check(m, 'full index', pinned(900));
    expect(c.verdict).toBe('fail');
    expect(c.detail).toContain('missed');
    expect(c.detail).toContain('a hard ceiling');
  });

  it('passes an improvement past the tolerance and asks for a re-pin', () => {
    const m = unmet();
    m.init.rssKib = 100 * 1024;
    const c = check(m, 'init peak RSS', pinned());
    expect(c.verdict).toBe('pass');
    expect(c.detail).toContain('re-pin');
  });

  // Run 49672849898 failed the ripgrep RSS row: 100 MiB against an 86 MiB pin
  // (±15%) on a new EPYC runner, while 49373680047 read 90 MiB on the old Xeon one.
  // The pin was moved to 95 MiB for the float, not the tolerance. Both observed
  // readings must pass; a real jump past the band must still fail.
  it('grades both observed ripgrep runner readings as pass, a real jump as regressed', async () => {
    const file = smokeBaselineFile('ripgrep');
    const baseline = parseSmokeBaseline(
      await Bun.file(file).json(),
      file,
      smokeCorpus('ripgrep', '14.1.1@4649aa970061'),
    );
    expect(baseline.metrics.init_rss_mib.tolerance).toBe(0.15);
    for (const mib of [90, 100]) {
      const m = good();
      m.init.rssKib = mib * 1024;
      const c = check(m, 'init peak RSS', baseline);
      expect(c.verdict).toBe('pass');
    }
    const m = good();
    m.init.rssKib = Math.round(baseline.metrics.init_rss_mib.value * 1.3 * 1024);
    const c = check(m, 'init peak RSS', baseline);
    expect(c.verdict).toBe('fail');
    expect(c.detail).toContain('regressed');
  });

  it('rejects a baseline for another pin, a stored target or a missing metric', () => {
    expect(() => parseSmokeBaseline(pinned(), 'x.json', 'x v2@def')).toThrow('pin moved');
    const target = pinned();
    (target.metrics.index_ms as { target?: number }).target = 2000;
    expect(() => parseSmokeBaseline(target, 'x.json', 'x v1@abc')).toThrow('no "target"');
    const partial = pinned();
    delete partial.metrics.index_to_source;
    expect(() => parseSmokeBaseline(partial, 'x.json', 'x v1@abc')).toThrow('pins exactly');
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

  it('only fetched rows are in the deep run', () => {
    const m = base();
    (m.repos[2] as CorpusRepo).deep = true;
    expect(validateManifest(m).join()).toContain('deep');
  });

  it('a scip indexer pins an exact version, and every download its digest and origin', () => {
    const m = base();
    const row = m.repos[0] as CorpusRepo;
    const commands = [['{tools}/scip-ruby', 'lib']];
    row.scip = { indexer: '@sourcegraph/scip-python@0.6.8', commands };
    expect(validateManifest(m)).toEqual([]);
    row.scip = { indexer: '@sourcegraph/scip-python@latest', commands };
    expect(validateManifest(m).join()).toContain('exact version');
    const url = 'https://github.com/o/tool/releases/download/v1.2.3/tool.gz';
    const tool = { as: 'tool', url, sha256: 'a'.repeat(64), unpack: 'gz' as const };
    row.scip = { indexer: 'tool@1.2.3', commands, downloads: [tool] };
    expect(validateManifest(m)).toEqual([]);
    for (const [bad, why] of [
      [{ sha256: 'latest' }, 'sha256 is not 64-hex'],
      [{ url: 'https://example.com/tool' }, 'GitHub release asset'],
      [{ as: '../tool' }, 'plain file name'],
    ] as const) {
      row.scip = { indexer: 'tool@1.2.3', commands, downloads: [{ ...tool, ...bad }] };
      expect(validateManifest(m).join()).toContain(why);
    }
    row.scip = { indexer: 'tool@1.2.3', commands: [], scope: '../x' };
    expect(validateManifest(m)).toHaveLength(2);
  });

  it.each([[null], [[]], ['indexer']])('rejects a non-object SCIP record (%p)', (scip) => {
    const m: Manifest = JSON.parse(JSON.stringify({ repos: [{ ...base().repos[0], scip }] }));
    expect(validateManifest(m)).toEqual(['repos[x]: scip must be an object']);
  });

  // JSON the types cannot vouch for: each is an error naming the field, never a TypeError.
  it.each([
    ['indexer', null],
    ['indexer', ['tool@1.2.3']],
    ['commands', null],
    ['commands', {}],
    ['commands', [['tool', 1]]],
    ['commands', [['tool', null]]],
    ['scope', null],
    ['scope', 3],
    ['encoding', null],
    ['downloads', null],
    ['downloads', {}],
    ['downloads', [null]],
    ['downloads', ['tool']],
    ['downloads[].as', [{ as: 1 }]],
    ['downloads[].url', [{ url: {} }]],
    ['downloads[].sha256', [{ sha256: null }]],
    ['downloads[].unpack', [{ unpack: null }]],
    ['compileFlags', '-O2'],
    ['compileFlags', [null]],
    ['runsProjectBuild', 'yes'],
  ])('names scip.%s when it is %j', (field, value) => {
    const key = field.split('[')[0] as string;
    const scip = { indexer: 'tool@1.2.3', commands: [['tool']], [key]: value };
    const m: Manifest = JSON.parse(JSON.stringify({ repos: [{ ...base().repos[0], scip }] }));
    expect(validateManifest(m).join('\n')).toContain(`repos[x]: scip.${field} `);
  });

  it.each([
    ['name', null],
    ['name', ['x']],
    ['url', null],
    ['tag', 1],
    ['commit', null],
    ['sha256', 7],
    ['subdir', null],
    ['subdir', 1],
    ['languages', [null]],
    ['deep', 'yes'],
    ['self', 'yes'],
    ['local', null],
  ])('names %s when it is %j', (field, value) => {
    const row = { ...base().repos[0], [field]: value };
    const m: Manifest = JSON.parse(JSON.stringify({ repos: [row] }));
    expect(validateManifest(m).join('\n')).toMatch(
      new RegExp(`^repos\\[.*\\]: .*\\b${field}\\b`, 'm'),
    );
  });

  it('rejects a manifest or a row that is no object', () => {
    for (const bad of ['null', '[]', '{"repos":{}}'])
      expect(validateManifest(JSON.parse(bad))).toEqual(['manifest has no `repos`']);
    expect(validateManifest(JSON.parse('{"repos":[null,"x"]}'))).toEqual([
      'repos[0] must be an object',
      'repos[1] must be an object',
    ]);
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
  it('is valid and names at least two deep repos', async () => {
    const m = (await Bun.file(
      `${import.meta.dir}/../../tests/corpus/manifest.json`,
    ).json()) as Manifest;
    expect(validateManifest(m)).toEqual([]);
    expect(m.repos.filter((r) => r.deep).length).toBeGreaterThanOrEqual(2);
  });

  it('gives a shell script its paths as arguments, so one with spaces stays whole', async () => {
    const m = (await Bun.file(
      `${import.meta.dir}/../../tests/corpus/manifest.json`,
    ).json()) as Manifest;
    const scripts = m.repos.flatMap((r) =>
      (r.scip?.commands ?? []).filter((c) => c[0] === 'sh').map((c) => c[2]),
    );
    expect(scripts.length).toBeGreaterThan(0);
    for (const script of scripts) expect(script).not.toMatch(/[{}]/);
  });

  it('pins a smoke baseline for every deep repo at its current pin', async () => {
    const m = (await Bun.file(
      `${import.meta.dir}/../../tests/corpus/manifest.json`,
    ).json()) as Manifest;
    for (const r of m.repos.filter((x) => x.deep)) {
      const file = smokeBaselineFile(r.name);
      const pin = `${r.tag}@${r.commit?.slice(0, 12)}`;
      parseSmokeBaseline(await Bun.file(file).json(), file, smokeCorpus(r.name, pin));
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
