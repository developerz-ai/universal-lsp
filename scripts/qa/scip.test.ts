import { describe, expect, it } from 'bun:test';

import { mkdirSync, rmSync } from 'node:fs';
import { join } from 'node:path';
import { scratchDir } from '../lib/scratch.ts';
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
import { ScipText } from './scip-text.ts';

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

/** For an index of no C++, whose text the score of references does not read. */
const noText = new ScipText({ documents: [] }, 'utf-16', new Map());

describe('documentCoverage', () => {
  it('reports sources never indexed, drops documents outside the scope, refuses duplicates', async () => {
    const root = scratchDir('ulsp-scip-coverage-').dir;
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
    const s = score(t, answers, noText);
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
    const s = score(
      truth,
      {
        definitions: ['pkg/a.py:0:6', 'pkg/a.py:9:0'], // one right, one extra; f() missed
        references: [
          { ref: atA, answers: ['pkg/a.py:0:6'] }, // right
          { ref: atB, answers: ['pkg/b.py:1:0'] }, // wrong
        ],
      },
      noText,
    );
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
    const s = score(
      truth,
      {
        definitions: [],
        references: [
          { ref: atA, answers: [] },
          { ref: atB, answers: ['x.py:1:0', 'pkg/a.py:3:4'] },
        ],
      },
      noText,
    );
    expect(s.references).toEqual({ truth: 2, answered: 1, matched: 1, recall: 0.5, precision: 1 });
    expect(s.definitions.precision).toBe(0); // nothing answered: 0, not NaN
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
    const s = score(t, { definitions: ['k.py:2:4'], references: [{ ref, answers: [] }] }, noText);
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
      const cxx = [b.certain.noOpinion, b.atName].map((pin) => pin !== undefined);
      expect([name, ...cxx]).toEqual([name, name === 'fmt', name === 'fmt']); // C++ alone
    }
  });

  // A run scored all 17 javapoet documents against 2,000 references and
  // printed this entry, but the row was left null: Score failed with "no
  // baseline". An unrecorded Java row must fail this guard again.
  it('records the measured javapoet run, so the Java run has a baseline to gate against', async () => {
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
      references: { recall: 0.952, precision: 0.966 },
      certain: { raw: 0.995, adjusted: 0.995, confirmed: 1842 },
    });
  });

  // Run 52028733789 scored ripgrep against 2,000 references and printed this entry, but for
  // `adjusted`: docs/engine/qa.md says what it counts as wrong.
  it('records the measured ripgrep run, so the Rust run has a baseline to gate against', async () => {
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
      references: { recall: 0.942, precision: 0.978 },
      certain: { raw: 0.985, adjusted: 0.997, confirmed: 11322 },
    });
  });

  // The counts of that run and of an old one (49778201697): the first passes the
  // pin, the second would be a regression by now. What the gate does not read is 0.
  it('gates the recorded ripgrep run against its pin, and fails the run before it', async () => {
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
    const scored = (matched: number, byPlace: number) => ({
      byKind: {},
      definitionsByKind: {},
      definitions: part(4990, 4323, 4213),
      references: part(2000, 1927, matched),
      byPlace,
      atName: null,
    });
    const measured = (judged: number, raw: number, impl: number) =>
      ({
        certain: {
          raw: of(judged, raw),
          adjusted: of(judged, raw + impl),
          outsideMacros: of(judged, raw),
          opinion: null,
          adjustments: {
            constructor: 0,
            module_function: 0,
            inherited_ivar: 0,
            local_member: 0,
            own_attribute: 0,
            own_class: 0,
            using: 0,
            impl,
          },
          unseen: 0,
          macroBody: 0,
          macroConfirmed: 0,
          silent: 0,
          noAnswer: 0,
          unjudged: 0,
        },
        candidate: of(0, 0),
        alone: of(0, 0),
      }) satisfies EdgeScores;
    const run = measured(11485, 11322, 117);
    expect(gate(scored(1885, 21), run, coverage, pinned)).toEqual([]);
    const before = gate(scored(1761, 0), measured(4315, 4167, 105), coverage, pinned);
    for (const metric of ['references.recall', 'certain.raw', 'certain.confirmed'])
      expect(before).toContainEqual(expect.stringContaining(metric));
    // Without the `impl` rule the same run falls under the new pin.
    const unruled = { ...run, certain: { ...run.certain, adjusted: of(11485, 11322) } };
    expect(gate(scored(1885, 21), unruled, coverage, pinned)).toEqual([
      expect.stringContaining('certain.adjusted'),
    ]);
  });
});
