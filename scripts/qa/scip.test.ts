import { describe, expect, it } from 'bun:test';

import { mkdirSync, mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { loadManifest } from './corpus-manifest.ts';
import { REPO_ROOT } from './lib/paths.ts';
import { documentCoverage } from './scip.ts';
import type { ScipDocument, ScipIndex } from './scip-decode.ts';
import type { EdgeScores } from './scip-edges.ts';
import { missedAnswers, missedDefinitions } from './scip-explain.ts';
import {
  BASELINE,
  type Baseline,
  gate,
  groundTruth,
  kindRows,
  missedRefs,
  score,
  symbolKind,
  type TruthRef,
} from './scip-score.ts';

const sample: ScipIndex = {
  documents: [
    {
      path: 'pkg/a.py',
      encoding: 'utf-16',
      occurrences: [
        { line: 0, character: 6, end: 7, symbol: 'py pkg `pkg.a`/A#', roles: 1 },
        { line: 3, character: 4, end: 5, symbol: 'py pkg `pkg.a`/f().', roles: 1 },
        { line: 5, character: 4, end: 5, symbol: 'local 0', roles: 1 },
        { line: 6, character: 0, end: 1, symbol: 'py pkg `pkg.a`/A#', roles: 0 },
        { line: 7, character: 0, end: 1, symbol: 'py stdlib `os`/path.', roles: 0 }, // external
      ],
    },
    {
      path: 'pkg/b.py',
      encoding: 'utf-16',
      occurrences: [{ line: 2, character: 9, end: 10, symbol: 'py pkg `pkg.a`/f().', roles: 0 }],
    },
  ],
};

describe('documentCoverage', () => {
  it('reports sources never indexed, drops documents outside the scope, refuses duplicates', async () => {
    const root = mkdtempSync(join(tmpdir(), 'ulsp-scip-coverage-'));
    try {
      mkdirSync(join(root, 'pkg'));
      await Bun.write(join(root, 'pkg/a.py'), 'def a(): pass\n');
      await Bun.write(join(root, 'pkg/b.py'), 'def b(): pass\n');
      const cover = (documents: ScipDocument[], sources: string[]) =>
        documentCoverage({ documents }, root, sources);
      const [a, b] = sample.documents as [ScipDocument, ScipDocument];
      expect(cover([a, b], ['pkg/a.py', 'pkg/b.py']).coverage).toEqual({ omitted: [], extra: [] });
      expect(cover([a], ['pkg/a.py', 'pkg/b.py']).coverage.omitted).toEqual(['pkg/b.py']);
      const narrowed = cover([a, b], ['pkg/a.py']);
      expect(narrowed.coverage.extra).toEqual(['pkg/b.py']);
      expect(narrowed.index.documents.map((d) => d.path)).toEqual(['pkg/a.py']);
      expect(() => cover([a, b, a], ['pkg/a.py', 'pkg/b.py'])).toThrow(/Duplicate/);
      expect(() => cover([a], [])).toThrow(/No source documents/);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });
});

describe('groundTruth', () => {
  it('keeps in-repo global definitions and their references; drops locals and externals', () => {
    const t = groundTruth(sample);
    expect(t.definitions.map((d) => `${d.path}:${d.line}:${d.character}`)).toEqual([
      'pkg/a.py:0:6',
      'pkg/a.py:3:4',
    ]);
    expect(
      t.references.map((r) => `${r.path}:${r.line}:${r.character}->${r.defs.map((d) => d.line)}`),
    ).toEqual(['pkg/a.py:6:0->0', 'pkg/b.py:2:9->3']);
  });

  // A symbol defined on two lines (a redefinition, an overload stub): both are
  // true definitions, and a reference answered with either one is right.
  it('keeps every definition site of a symbol and accepts any of them', () => {
    const twice: ScipIndex = {
      documents: [
        {
          path: 'm.py',
          encoding: 'utf-16',
          occurrences: [
            { line: 1, character: 0, end: 1, symbol: 'py p `m`/g().', roles: 1 },
            { line: 4, character: 0, end: 1, symbol: 'py p `m`/g().', roles: 1 },
            { line: 9, character: 2, end: 3, symbol: 'py p `m`/g().', roles: 0 },
          ],
        },
      ],
    };
    const t = groundTruth(twice);
    expect(t.definitions.map((d) => `${d.path}:${d.line}:${d.character}`)).toEqual([
      'm.py:1:0',
      'm.py:4:0',
    ]);
    const ref = t.references[0] as TruthRef;
    const answers = {
      definitions: ['m.py:1:0', 'm.py:4:0'],
      references: [{ ref, answers: ['m.py:4:0'] }],
    };
    const s = score(t, answers);
    expect(s.definitions.precision).toBe(1);
    expect(s.references.matched).toBe(1);
    expect(missedRefs(answers)).toEqual([]);
  });

  // A symbol with N sites and M references must not cost N x M objects: every
  // reference holds the symbol's one (frozen) site list.
  it('shares one immutable definition-site list per symbol across its references', () => {
    const many: ScipIndex = {
      documents: [
        {
          path: 'm.py',
          encoding: 'utf-16',
          occurrences: [
            { line: 1, character: 0, end: 1, symbol: 'py p `m`/g().', roles: 1 },
            { line: 4, character: 0, end: 1, symbol: 'py p `m`/g().', roles: 1 },
            { line: 8, character: 2, end: 3, symbol: 'py p `m`/g().', roles: 0 },
            { line: 9, character: 2, end: 3, symbol: 'py p `m`/g().', roles: 0 },
          ],
        },
      ],
    };
    const [r1, r2] = groundTruth(many).references as [TruthRef, TruthRef];
    expect(r1.defs).toBe(r2.defs);
    expect(Object.isFrozen(r1.defs)).toBe(true);
  });
});

describe('symbolKind', () => {
  it('reads the kind from the last SCIP descriptor', () => {
    expect(symbolKind('py pkg `pkg.a`/A#')).toBe('type');
    expect(symbolKind('py pkg `pkg.a`/f().')).toBe('function');
    expect(symbolKind('py pkg `pkg.a`/A#m().')).toBe('function');
    expect(symbolKind('py pkg `pkg.a`/f().(x)')).toBe('parameter');
    expect(symbolKind('py pkg `pkg.a`/A#[T]')).toBe('type-parameter');
    expect(symbolKind('py pkg `pkg.a`/A#x.')).toBe('term');
    expect(symbolKind('py pkg `pkg.a`/')).toBe('namespace');
  });
});

describe('score', () => {
  const truth = groundTruth(sample);
  const [atA, atB] = truth.references as [TruthRef, TruthRef];

  it('measures definition recall/precision by site (path, line, column) and reference accuracy', () => {
    const s = score(truth, {
      definitions: ['pkg/a.py:0:6', 'pkg/a.py:9:0'], // one right, one extra; f() missed
      references: [
        { ref: atA, answers: ['pkg/a.py:0:6'] }, // right
        { ref: atB, answers: ['pkg/b.py:1:0'] }, // wrong
      ],
    });
    expect(s.definitions).toEqual({
      truth: 2,
      answered: 2,
      matched: 1,
      recall: 0.5,
      precision: 0.5,
    });
    expect(s.references).toEqual({
      truth: 2,
      answered: 2,
      matched: 1,
      recall: 0.5,
      precision: 0.5,
    });
  });

  it('counts an empty answer against recall only, and any matching location as right', () => {
    const s = score(truth, {
      definitions: [],
      references: [
        { ref: atA, answers: [] },
        { ref: atB, answers: ['x.py:1:0', 'pkg/a.py:3:4'] },
      ],
    });
    expect(s.references).toEqual({ truth: 2, answered: 1, matched: 1, recall: 0.5, precision: 1 });
    expect(s.definitions.precision).toBe(0); // nothing answered: 0, not NaN
  });

  it('scores two symbols at one position each against its own target, and reports misses alike', () => {
    // A SCIP document may name two symbols at the same start (an import alias
    // and its target): each sampled occurrence keeps its own expected def.
    const first = { ...atB, defs: [{ path: 'pkg/a.py', line: 3, character: 4 }] };
    const second = { ...atB, defs: [{ path: 'pkg/c.py', line: 7, character: 0 }] };
    const answers = {
      definitions: [],
      references: [
        { ref: first, answers: ['pkg/a.py:3:4'] },
        { ref: second, answers: ['pkg/a.py:3:4'] },
      ],
    };
    expect(score(truth, answers).references.matched).toBe(1);
    expect(missedRefs(answers)).toEqual([
      { at: 'pkg/b.py:2:9', want: 'pkg/c.py:7:0', got: ['pkg/a.py:3:4'] },
    ]);
  });
});

it('explains misses by kind, and whether ulsp indexes the target', () => {
  const truth = groundTruth(sample);
  const [atA, atB] = truth.references as [TruthRef, TruthRef];
  const answers = {
    definitions: ['pkg/a.py:0:6'],
    references: [
      { ref: atA, answers: [] },
      { ref: atB, answers: ['pkg/b.py:1:0'] },
    ],
  };
  const a = { id: 0, kind: 'class', name: 'A', path: 'pkg/a.py', line: 1, end_line: 2 };
  const graph = { nodes: new Map([[0, a]]), edges: [] };
  expect(missedAnswers(answers, graph).map((m) => m.cause)).toEqual([
    'no answer for a type; target indexed',
    'wrong answer for a function; target not in our index',
  ]);
  expect(missedDefinitions(truth, answers)).toEqual([
    { cause: 'function not listed', example: 'pkg/a.py:4' },
  ]);
});

describe('score by kind', () => {
  // A function and its parameter on one line are two definitions at two
  // columns: each is credited only when ulsp names its own site, and every kind
  // seen on either side gets a row.
  it('credits each kind only for its own site on a shared line, and reports the union of kinds', () => {
    const idx: ScipIndex = {
      documents: [
        {
          path: 'k.py',
          encoding: 'utf-16',
          occurrences: [
            { line: 2, character: 4, end: 5, symbol: 'py p `k`/f().', roles: 1 },
            { line: 2, character: 6, end: 7, symbol: 'py p `k`/f().(x)', roles: 1 },
            { line: 3, character: 0, end: 1, symbol: 'py p `k`/T#', roles: 1 },
            { line: 5, character: 8, end: 9, symbol: 'py p `k`/T#', roles: 0 },
          ],
        },
      ],
    };
    const t = groundTruth(idx);
    const ref = t.references[0] as TruthRef;
    // ulsp reports f at k.py:2:4 and nothing for its parameter x at 2:6.
    const s = score(t, { definitions: ['k.py:2:4'], references: [{ ref, answers: [] }] });
    expect(s.definitionsByKind).toEqual({
      function: { truth: 1, matched: 1 },
      parameter: { truth: 1, matched: 0 },
      type: { truth: 1, matched: 0 },
    });
    expect(s.definitions).toMatchObject({ truth: 3, answered: 1, matched: 1 });
    expect(kindRows(s).map((r) => r[0])).toEqual(['function', 'parameter', 'type']);
  });
});

describe('the checked-in baseline', () => {
  // `null` is a row whose first run is not recorded yet: `bin/qa scip` fails it as
  // "no baseline", so it is visible here and can never pass.
  it('has a complete or null row for exactly the manifest rows that pin a SCIP indexer', async () => {
    const pinned = (await loadManifest()).repos.filter((r) => r.scip).map((r) => r.name);
    const base = (await Bun.file(join(REPO_ROOT, BASELINE)).json()) as Record<string, unknown>;
    expect(Object.keys(base).filter((k) => k !== 'comment')).toEqual(pinned);
    for (const name of pinned) {
      const b = base[name] as Baseline | null;
      if (b === null) continue;
      expect(Number.isInteger(b.refs) && b.refs > 0).toBe(true);
      for (const part of ['definitions', 'references'] as const)
        for (const m of ['recall', 'precision'] as const) expect(b[part][m]).toBeWithin(0, 1.0001);
      for (const m of ['raw', 'adjusted'] as const) expect(b.certain[m]).toBeWithin(0, 1.0001);
      expect(b.certain.adjusted).toBeGreaterThanOrEqual(b.certain.raw);
    }
  });

  // Nightly QA scored all 17 javapoet documents against 2,000 references and
  // printed this entry, but the row was left null: Score failed with "no
  // baseline". An unrecorded Java row must fail this guard again.
  it('records the measured javapoet run, so the Java nightly has a baseline to gate against', async () => {
    const base = (await Bun.file(join(REPO_ROOT, BASELINE)).json()) as Record<string, unknown>;
    const java = base.javapoet as Baseline | null;
    expect(java).not.toBeNull();
    expect(java!.refs).toBe(2000);
    expect(java!.coverage).toBeUndefined();
    for (const part of ['definitions', 'references'] as const)
      for (const m of ['recall', 'precision'] as const)
        expect(Number.isFinite(java![part][m])).toBe(true);
    for (const m of ['raw', 'adjusted'] as const)
      expect(Number.isFinite(java!.certain[m])).toBe(true);
    expect(java).toEqual({
      refs: 2000,
      definitions: { recall: 0.982, precision: 0.97 },
      references: { recall: 0.911, precision: 0.925 },
      certain: { raw: 0.99, adjusted: 0.99 },
    });
  });

  // Nightly QA scored ripgrep against 2,000 references on merged main 56da8b0
  // (release 0.3.0) and printed this entry in run 49672849898. The #285 pin came
  // from the older a08983fc/0.2.1 run and was too high for the Rust type
  // inference in #287/#288, so Score failed on certain 0.966 < baseline 0.988.
  it('records the re-pinned ripgrep run from merged main, so the Rust nightly gates against the measured revision', async () => {
    const base = (await Bun.file(join(REPO_ROOT, BASELINE)).json()) as Record<string, unknown>;
    const rust = base.ripgrep as Baseline | null;
    expect(rust).not.toBeNull();
    expect(rust?.refs).toBe(2000);
    expect(rust?.coverage).toEqual({
      omitted: ['crates/globset/src/serde_impl.rs'],
      extra: [],
    });
    for (const part of ['definitions', 'references'] as const)
      for (const m of ['recall', 'precision'] as const)
        expect(Number.isFinite(rust?.[part][m])).toBe(true);
    for (const m of ['raw', 'adjusted'] as const)
      expect(Number.isFinite(rust?.certain[m])).toBe(true);
    expect(rust).toEqual({
      refs: 2000,
      coverage: {
        omitted: ['crates/globset/src/serde_impl.rs'],
        extra: [],
      },
      definitions: { recall: 0.844, precision: 0.974 },
      references: { recall: 0.88, precision: 0.913 },
      certain: { raw: 0.965, adjusted: 0.965 },
    });
  });

  // The exact measurement printed by the Score step of nightly 49672849898,
  // run at merged main 56da8b0. Re-pinning is only correct if that run gates
  // clean; the old #285 pin must still fail it, or the guard was weakened.
  it('gates the merged-main ripgrep measurement against the re-pinned baseline, not the stale #285 pin', async () => {
    const base = (await Bun.file(join(REPO_ROOT, BASELINE)).json()) as Record<string, unknown>;
    const pinned = base.ripgrep as Baseline;
    // The run's own counts and coverage, not the pin's: the gate sees what it saw.
    const coverage = { omitted: ['crates/globset/src/serde_impl.rs'], extra: [] };
    const part = (truth: number, answered: number, matched: number) => ({
      truth,
      answered,
      matched,
      recall: matched / truth,
      precision: matched / answered,
    });
    const of = (judged: number, right: number) => ({ judged, right, precision: right / judged });
    const scored = {
      byKind: {},
      definitionsByKind: {},
      definitions: part(4990, 4323, 4213),
      references: part(2000, 1927, 1761),
    };
    const measured = {
      certain: {
        raw: of(4315, 4167),
        adjusted: of(4315, 4167),
        adjustments: { constructor: 0, module_function: 0, own_class: 0, using: 0, impl: 0 },
        unseen: 0,
        silent: 113,
        noAnswer: 4,
        unjudged: 1,
      },
      candidate: of(12281, 1441),
    } satisfies EdgeScores;
    expect(gate(scored, measured, coverage, pinned)).toEqual([]);
    const stale = {
      ...pinned,
      definitions: { recall: 0.79, precision: 0.973 },
      references: { recall: 0.82, precision: 0.891 },
      certain: { raw: 0.988, adjusted: 0.988 },
    };
    const failures = gate(scored, measured, coverage, stale);
    expect(failures).toContainEqual(expect.stringContaining('certain.raw'));
    expect(failures).toContainEqual(expect.stringContaining('certain.adjusted'));
  });
});
