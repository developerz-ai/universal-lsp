import { describe, expect, it } from 'bun:test';
import { mkdirSync, readdirSync, readFileSync, symlinkSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { REPO_ROOT } from '../lib/git.ts';
import { Scratch } from './lib/paths.ts';
import {
  checkTriage,
  coverage,
  globMatch,
  isTriageTestFile,
  TRIAGE_DIR,
  unpaired,
} from './triage.ts';

const record = {
  kind: 'callers',
  symbol: 'Session (engine/session.cpp:12)',
  items: ['cli/main.cpp#run'],
  side: 'theirs-only',
  verdict: 'theirs_wrong',
  reason: 'codegraph matched a same-named function in another namespace',
};
const identity = {
  repo: 'universal-lsp',
  commit: '664c2a84',
  codegraph: '0.9.0',
};
const file = (records: unknown[]) => ({
  ...identity,
  symbols: 8,
  records,
});
const exists = (p: string) =>
  ['tests/engine/mcp/mcp_tools_test.cpp', 'README.md', 'tests/corpus/scip/baseline.json'].includes(
    p,
  );

describe('differential triage records', () => {
  it('accepts a complete record', () => {
    expect(checkTriage(file([record]), exists)).toEqual([]);
  });

  it('flags a verdict outside the three, a missing reason, and a bad side', () => {
    const bad = checkTriage(
      file([{ ...record, verdict: 'unsure', reason: ' ', side: 'both' }]),
      exists,
    );
    expect(bad.join('\n')).toContain('verdict');
    expect(bad.join('\n')).toContain('reason');
    expect(bad.join('\n')).toContain('side');
  });

  it('demands a fix for "ours wrong": an existing test or an issue link', () => {
    const ours = { ...record, verdict: 'ours_wrong' };
    expect(checkTriage(file([ours]), exists).join('\n')).toContain('fix');
    expect(checkTriage(file([{ ...ours, fix: 'tests/nope_test.cpp' }]), exists)).toHaveLength(1);
    // An existing file that is no test proves nothing was pinned.
    expect(checkTriage(file([{ ...ours, fix: 'README.md' }]), exists)).toHaveLength(1);
    // Under tests/ is not enough: a baseline or fixture is data, not a test.
    expect(
      checkTriage(file([{ ...ours, fix: 'tests/corpus/scip/baseline.json' }]), exists),
    ).toHaveLength(1);
    expect(
      checkTriage(file([{ ...ours, fix: 'tests/engine/mcp/mcp_tools_test.cpp' }]), exists),
    ).toEqual([]);
    expect(
      checkTriage(
        file([{ ...ours, fix: 'https://github.com/developerz-ai/universal-lsp/issues/7' }]),
        exists,
      ),
    ).toEqual([]);
  });

  it('flags a record that names no items', () => {
    expect(checkTriage(file([{ ...record, items: [] }]), exists).join('\n')).toContain('items');
  });

  it('flags a header without its provenance and a missing record list', () => {
    expect(checkTriage({ records: [record] }, exists).join('\n')).toContain('commit');
    expect(checkTriage({ ...file([]), records: null }, exists).join('\n')).toContain('records');
  });

  it('every checked-in triage file is complete', () => {
    const dir = join(REPO_ROOT, TRIAGE_DIR);
    const files = readdirSync(dir).filter((f) => f.endsWith('.json') && !f.endsWith('.diff.json'));
    expect(files.length).toBeGreaterThan(0);
    for (const f of files) {
      const problems = checkTriage(JSON.parse(readFileSync(join(dir, f), 'utf8')), (p) =>
        isTriageTestFile(REPO_ROOT, p),
      );
      expect({ file: f, problems }).toEqual({ file: f, problems: [] });
    }
  });
});

describe('triage coverage of the raw differential', () => {
  const raw = {
    ...identity,
    problems: [],
    triage: [
      {
        kind: 'callers',
        symbol: 'S (a.cpp:1)',
        oursOnly: ['graph-lite/src/a.cpp#f', 'engine/x.cpp#g'],
        theirsOnly: ['b.cpp#h'],
      },
      { kind: 'search', symbol: 'S (a.cpp:1)', oursOnly: [], theirsOnly: [] },
    ],
  };
  const rec = (over: Record<string, unknown>) => ({
    kind: 'callers',
    symbol: 'S (a.cpp:1)',
    side: 'ours-only',
    items: ['graph-lite/src/**'],
    verdict: 'both_acceptable',
    reason: 'r',
    ...over,
  });

  it('globs: ** spans directories, * stays inside one segment, the rest is literal', () => {
    expect(globMatch('graph-lite/src/**', 'graph-lite/src/a/b.cpp#f')).toBe(true);
    expect(globMatch('graph-lite/*.cpp#f', 'graph-lite/src/a.cpp#f')).toBe(false);
    expect(globMatch('engine/x.cpp#g', 'engine/x.cpp#g')).toBe(true);
    expect(globMatch('S (a.cpp:1)', 'S (a.cpp:1)')).toBe(true);
    expect(globMatch('a.cpp', 'abcpp')).toBe(false);
  });

  it('rejects a raw report with no triage array', () => {
    expect(coverage({ repo: 'universal-lsp' }, { records: [] })).toEqual([
      'raw report must provide a triage array',
    ]);
  });

  it('rejects a different comparison identity even with no differing items', () => {
    for (const key of ['repo', 'commit', 'codegraph']) {
      expect(coverage({ ...identity, [key]: 'changed', triage: [] }, file([]))).toEqual([
        `comparison identity mismatch: ${key}`,
      ]);
    }
  });

  it('does not reuse a verdict for a changed source snapshot at the same commit', () => {
    const source = { ...raw, sourceSha256: 'a'.repeat(64) };
    expect(coverage(source, { ...file([]), sourceSha256: 'b'.repeat(64) })).toEqual([
      'comparison identity mismatch: sourceSha256',
    ]);
  });

  it('rejects a digest declared only by the verdicts', () => {
    expect(coverage(raw, { ...file([]), sourceSha256: 'a'.repeat(64) })).toEqual([
      'comparison identity mismatch: sourceSha256',
    ]);
  });

  it('reports null verdict records as errors in both checks', () => {
    expect(checkTriage(file([null]), exists)[0]).toContain('record 0');
    expect(coverage(raw, file([null]))[0]).toContain('record 0');
  });

  it('rejects failed or malformed comparisons before coverage', () => {
    expect(coverage({ ...raw, problems: ['query failed'] }, file([]))[0]).toMatch(/problems/);
    expect(
      coverage(
        { ...raw, triage: [{ kind: 'callers', symbol: 'S', oursOnly: '', theirsOnly: [] }] },
        file([]),
      )[0],
    ).toMatch(/invalid comparison/);
  });

  it('requires a regular test file inside the checkout', () => {
    using scratch = new Scratch('triage-fix');
    const root = join(scratch.dir, 'repo');
    mkdirSync(join(root, 'directory_test.cpp'), { recursive: true });
    writeFileSync(join(root, 'real_test.cpp'), '');
    writeFileSync(join(scratch.dir, 'other_test.cpp'), '');
    expect(isTriageTestFile(root, 'real_test.cpp')).toBe(true);
    expect(isTriageTestFile(root, 'directory_test.cpp')).toBe(false);
    expect(isTriageTestFile(root, '../other_test.cpp')).toBe(false);
    if (process.platform !== 'win32') {
      writeFileSync(join(root, 'README.md'), '');
      symlinkSync('README.md', join(root, 'alias_test.cpp'));
      expect(isTriageTestFile(root, 'alias_test.cpp')).toBe(false);
    }
  });

  it('accepts empty verdicts exactly when the report has no differences', () => {
    expect(checkTriage(file([]), exists)).toEqual([]);
    expect(coverage({ ...identity, problems: [], triage: [] }, file([]))).toEqual([]);
    expect(coverage(raw, file([]))).toHaveLength(3);
  });

  it('names every raw item no record covers', () => {
    const problems = coverage(raw, file([rec({})]));
    expect(problems).toHaveLength(2);
    expect(problems.join('\n')).toContain('engine/x.cpp#g');
    expect(problems.join('\n')).toContain('b.cpp#h');
  });

  it('flags an item two records cover, and passes when each is covered once', () => {
    const all = [
      rec({}),
      rec({ items: ['engine/**'] }),
      rec({ side: 'theirs-only', items: ['b.cpp#h'] }),
    ];
    expect(coverage(raw, file(all))).toEqual([]);
    const twice = coverage(raw, file([...all, rec({ items: ['**'] })]));
    expect(twice.join('\n')).toContain('covered by 2 records');
  });

  it('flags a record that covers nothing in the raw report: a stale verdict', () => {
    const stale = coverage(
      raw,
      file([
        rec({}),
        rec({ items: ['engine/**'] }),
        rec({ side: 'theirs-only', items: ['b.cpp#h'] }),
        rec({ items: ['gone/**'] }),
      ]),
    );
    expect(stale.join('\n')).toContain('covers nothing');
  });

  // A verdict file with no raw report cannot be checked for coverage at all.
  it('pairs every verdict file with its raw report, and every raw report with verdicts', () => {
    expect(unpaired(['a.json', 'a.diff.json'])).toEqual([]);
    expect(unpaired(['b.json']).join('\n')).toContain('b.diff.json');
    expect(unpaired(['c.diff.json']).join('\n')).toContain('c.json');
    expect(unpaired(readdirSync(join(REPO_ROOT, TRIAGE_DIR)))).toEqual([]);
  });

  it('every checked-in triage covers its raw differential exactly', () => {
    const dir = join(REPO_ROOT, TRIAGE_DIR);
    const raws = readdirSync(dir).filter((f) => f.endsWith('.diff.json'));
    expect(raws.length).toBeGreaterThan(0);
    for (const f of raws) {
      const verdicts = f.replace(/\.diff\.json$/, '.json');
      const problems = coverage(
        JSON.parse(readFileSync(join(dir, f), 'utf8')),
        JSON.parse(readFileSync(join(dir, verdicts), 'utf8')),
      );
      expect({ file: verdicts, problems: problems.slice(0, 20), count: problems.length }).toEqual({
        file: verdicts,
        problems: [],
        count: 0,
      });
    }
  });
});
