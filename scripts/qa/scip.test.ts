import { describe, expect, it } from 'bun:test';

import { mkdirSync, mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

import { loadManifest } from './corpus-manifest.ts';
import { REPO_ROOT } from './lib/paths.ts';
import { answerLocations } from './lsp/ask.ts';
import { documentCoverage } from './scip.ts';
import type { ScipDocument, ScipIndex } from './scip-decode.ts';
import type { EdgeScores } from './scip-edges.ts';
import { missedAnswers, missedDefinitions } from './scip-explain.ts';
import {
  BASELINE,
  type Baseline,
  baselineEntry,
  gate,
  groundTruth,
  improvements,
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

describe('gate', () => {
  const whole = { omitted: [], extra: [] };
  const edges = (raw: number, adjusted = raw): EdgeScores => {
    const of = (precision: number) => ({ judged: 1000, right: precision * 1000, precision });
    return {
      certain: {
        raw: of(raw),
        adjusted: of(adjusted),
        adjustments: { constructor: 0, module_function: 0, own_class: 0, using: 0 },
        unseen: 0,
        silent: 0,
        noAnswer: 0,
        unjudged: 0,
      },
      candidate: of(0.1),
    };
  };
  const certain = { raw: 0.9, adjusted: 0.9 };
  const at = (r: number, p: number, sampled = 5) => ({
    byKind: {},
    definitionsByKind: {},
    definitions: { truth: 1, answered: 1, matched: 1, recall: r, precision: p },
    references: { truth: sampled, answered: 1, matched: 1, recall: r, precision: p },
  });

  it('passes within one point of the baseline and fails past it, naming the metric', () => {
    const base = { recall: 0.8, precision: 0.9 };
    const baseline = { definitions: base, references: base, certain };
    expect(gate(at(0.795, 0.895), edges(0.9), whole, { refs: 5, ...baseline })).toEqual([]);
    const bad = gate(at(0.78, 0.9), edges(0.9), whole, { refs: 5, ...baseline });
    expect(bad).toHaveLength(2);
    expect(bad[0]).toContain('definitions.recall');
  });

  it('fails a repo with no baseline, whatever it scored', () => {
    expect(gate(at(1, 1), edges(0.9), whole, null)).toEqual([
      expect.stringContaining('no baseline'),
    ]);
  });

  it('fails when the truth set is not the one the baseline was measured on', () => {
    const base = { recall: 0.8, precision: 0.9 };
    const baseline = { refs: 5, definitions: base, references: base, certain };
    const short = gate(at(0.8, 0.9), edges(0.9), { omitted: ['a.go'], extra: [] }, baseline);
    expect(short).toEqual([expect.stringContaining('omitted documents changed')]);
    expect(short[0]).toContain('+a.go');
    const known = { ...baseline, coverage: { omitted: ['a.go'], extra: ['gen.go'] } };
    expect(gate(at(0.8, 0.9), edges(0.9), { omitted: ['a.go'], extra: ['gen.go'] }, known)).toEqual(
      [],
    );
    expect(gate(at(0.8, 0.9), edges(0.9), whole, known)).toHaveLength(2);
  });

  it('names a baseline left behind by an improvement, without failing', () => {
    const base = { recall: 0.2, precision: 0.9 };
    const baseline = { refs: 5, definitions: base, references: base, certain };
    expect(gate(at(0.8, 0.9), edges(0.9), whole, baseline)).toEqual([]);
    expect(improvements(at(0.8, 0.9), edges(0.9), baseline)).toHaveLength(2);
    expect(improvements(at(0.205, 0.9), edges(0.9), baseline)).toEqual([]);
  });

  it('gates certain-edge precision, raw and adjusted, and holds a target once met', () => {
    const base = { recall: 0.8, precision: 0.9 };
    const row = (raw: number, adjusted: number) => ({
      refs: 5,
      definitions: base,
      references: base,
      certain: { raw, adjusted },
    });
    const run = (now: [number, number], was: [number, number]) =>
      gate(at(0.8, 0.9), edges(...now), whole, row(...was));
    expect(run([0.88, 0.893], [0.88, 0.893])).toEqual([]); // under the target, not yet met
    expect(run([0.86, 0.893], [0.88, 0.893])).toEqual([expect.stringContaining('certain.raw')]);
    // Half a point of drift is inside the tolerance, but not below a target already met.
    expect(run([0.94, 0.949], [0.94, 0.953])).toEqual([expect.stringContaining('0.95 target')]);
  });

  it('prints the entry to record, rounded down, with the coverage only when it is partial', () => {
    expect(baselineEntry(at(0.8159, 0.9), edges(0.9), whole)).toEqual({
      refs: 5,
      definitions: { recall: 0.815, precision: 0.9 },
      references: { recall: 0.815, precision: 0.9 },
      certain,
    });
    const coverage = { omitted: ['a.go'], extra: [] };
    expect(baselineEntry(at(1, 1), edges(0.9), coverage).coverage).toEqual(coverage);
  });

  // A smaller sample is a different measurement: one right answer out of one
  // must not stand in for the 2,000-reference baseline. The size compared is
  // the sample actually scored, not the --refs asked for: an index with 1,999
  // references asked for 2,000 still yields 1,999.
  it("refuses to compare a sample size other than the baseline's, counting what was scored", () => {
    const base = { recall: 0.8, precision: 0.9 };
    const baseline = { refs: 2000, definitions: base, references: base, certain };
    expect(gate(at(1, 1, 2000), edges(0.9), whole, baseline)).toEqual([]);
    const refused = gate(at(1, 1, 1), edges(0.9), whole, baseline);
    expect(refused).toHaveLength(1);
    expect(refused[0]).toContain('--refs 2000');
    const short = gate(at(1, 1, 1999), edges(0.9), whole, baseline);
    expect(short).toHaveLength(1);
    expect(short[0]).toContain('scored 1999');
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

  // Nightly QA scored ripgrep against 2,000 references and printed this entry,
  // but the row was left null: Score failed with "no baseline". An unrecorded
  // Rust row must fail this guard again.
  it('records the measured ripgrep run, so the Rust nightly has a baseline to gate against', async () => {
    const base = (await Bun.file(join(REPO_ROOT, BASELINE)).json()) as Record<string, unknown>;
    const rust = base.ripgrep as Baseline | null;
    expect(rust).not.toBeNull();
    expect(rust!.refs).toBe(2000);
    expect(rust!.coverage).toEqual({
      omitted: ['crates/globset/src/serde_impl.rs'],
      extra: [],
    });
    for (const part of ['definitions', 'references'] as const)
      for (const m of ['recall', 'precision'] as const)
        expect(Number.isFinite(rust![part][m])).toBe(true);
    for (const m of ['raw', 'adjusted'] as const)
      expect(Number.isFinite(rust!.certain[m])).toBe(true);
    expect(rust).toEqual({
      refs: 2000,
      coverage: {
        omitted: ['crates/globset/src/serde_impl.rs'],
        extra: [],
      },
      definitions: { recall: 0.79, precision: 0.973 },
      references: { recall: 0.82, precision: 0.891 },
      certain: { raw: 0.988, adjusted: 0.988 },
    });
  });
});

describe('answerLocations', () => {
  const root = '/tmp/qa-scratch';
  const at = { start: { line: 3, character: 4 } };

  it('keeps answers inside the scratch tree as path:line:character', () => {
    expect(
      answerLocations(root, [{ uri: pathToFileURL(join(root, 'pkg/a.py')).href, range: at }]),
    ).toEqual(['pkg/a.py:3:4']);
  });

  // A jump into site-packages or a sibling dir is a wrong answer, not no answer:
  // dropping it would hide it from precision.
  it('keeps an answer outside the scratch tree as a non-matching answer', () => {
    const got = answerLocations(root, [
      { uri: 'file:///usr/lib/python3/os.py', range: at },
      { uri: `${pathToFileURL(root).href}-other/x.py`, range: at },
    ]);
    expect(got).toEqual([
      'file:///usr/lib/python3/os.py:3:4',
      `${pathToFileURL(root).href}-other/x.py:3:4`, // a bare-prefix slice would leave '-other/x.py'
    ]);
    const truth = groundTruth(sample);
    const ref = truth.references[0] as TruthRef;
    const s = score(truth, { definitions: [], references: [{ ref, answers: got }] });
    expect(s.references.answered).toBe(1);
    expect(s.references.matched).toBe(0);
  });
});
