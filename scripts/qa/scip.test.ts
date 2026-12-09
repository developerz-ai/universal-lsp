import { describe, expect, it } from 'bun:test';

import { mkdirSync, mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

import { run } from '../lib/cmd.ts';
import { loadManifest } from './corpus-manifest.ts';
import { REPO_ROOT } from './lib/paths.ts';
import { answerLocations } from './lsp/ask.ts';
import {
  assertDocumentCoverage,
  decodeScip,
  lspEncoding,
  prepareScipRepository,
  rebase,
  type ScipDocument,
  type ScipIndex,
  scipGitOverrides,
} from './scip.ts';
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

it('initializes and commits a SCIP scratch repo with local Git settings isolated', async () => {
  const root = mkdtempSync(join(tmpdir(), 'ulsp-scip-git-'));
  try {
    const repo = join(root, 'repo');
    mkdirSync(repo);
    const config = join(root, 'gitconfig');
    const globalIgnore = join(root, 'ignore');
    await Bun.write(globalIgnore, '*\n');
    await Bun.write(
      config,
      `[commit]\n  gpgSign = true\n[gpg]\n  program = missing-gpg\n[core]\n  excludesFile = ${globalIgnore}\n`,
    );
    await Bun.write(join(repo, '.gitignore'), 'ignored.py\n');
    await Bun.write(join(repo, 'ignored.py'), 'ignored');
    await Bun.write(join(repo, 'target.py'), 'def f(): pass\n');
    const env = { ...process.env, HOME: root, XDG_CONFIG_HOME: root, GIT_DIR: 'absent.git' };
    await Bun.write(join(root, '.gitconfig'), await Bun.file(config).text());
    expect(scipGitOverrides(env).GIT_DIR).toBeUndefined();
    await prepareScipRepository(repo, env);
    expect(
      (await run(['git', 'show', 'HEAD:target.py'], repo, { ...env, ...scipGitOverrides(env) }))
        .stdout,
    ).toBe('def f(): pass\n');
    expect(
      (await run(['git', 'ls-files'], repo, { ...env, ...scipGitOverrides(env) })).stdout,
    ).not.toContain('ignored.py');
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

/** A tiny protobuf writer: just the wire types the SCIP subset uses. */
const varint = (n: number): number[] => {
  const out: number[] = [];
  let v = n >>> 0;
  while (v >= 0x80) {
    out.push((v & 0x7f) | 0x80);
    v >>>= 7;
  }
  out.push(v);
  return out;
};
const tag = (field: number, wire: number) => varint((field << 3) | wire);
const bytes = (field: number, body: number[]) => [
  ...tag(field, 2),
  ...varint(body.length),
  ...body,
];
const str = (field: number, s: string) => bytes(field, [...new TextEncoder().encode(s)]);
const int = (field: number, n: number) => [...tag(field, 0), ...varint(n)];
const packed = (field: number, ns: number[]) => bytes(field, ns.flatMap(varint));

const occ = (range: number[], symbol: string, roles?: number) => [
  ...packed(1, range),
  ...str(2, symbol),
  ...(roles === undefined ? [] : int(3, roles)),
];
const doc = (path: string, occs: number[][], extra: number[] = []) => [
  ...str(1, path),
  ...occs.flatMap((o) => bytes(2, o)),
  ...extra,
];
const index = (docs: number[][], extra: number[] = []) =>
  new Uint8Array([...extra, ...docs.flatMap((d) => bytes(2, d))]);

const DEF = 'scip-python python fastapi 0.1 `fastapi.app`/App#';

describe('decodeScip', () => {
  it('reads documents, occurrences, 3- and 4-element ranges and roles', () => {
    const idx = decodeScip(
      index([doc('fastapi/app.py', [occ([4, 6, 9], DEF, 1), occ([10, 2, 12, 3], DEF)], int(6, 2))]),
    );
    expect(idx.documents).toHaveLength(1);
    const d = idx.documents[0];
    expect(d?.path).toBe('fastapi/app.py');
    expect(d?.encoding).toBe('utf-16');
    expect(d?.occurrences).toEqual([
      { line: 4, character: 6, symbol: DEF, roles: 1 },
      { line: 10, character: 2, symbol: DEF, roles: 0 },
    ]);
  });

  it('reads the project root the document paths are relative to', () => {
    const meta = bytes(1, [...int(1, 0), ...str(3, 'file:///tmp/x/fastapi')]);
    expect(decodeScip(index([], meta)).projectRoot).toBe('file:///tmp/x/fastapi');
  });

  it('skips fields it does not know, of every wire type', () => {
    const unknown = [
      ...int(15, 7), // varint
      ...tag(14, 1),
      ...[1, 2, 3, 4, 5, 6, 7, 8], // fixed64
      ...str(13, 'metadata'), // length-delimited
      ...tag(12, 5),
      ...[1, 2, 3, 4], // fixed32
    ];
    const idx = decodeScip(index([doc('a.py', [occ([0, 0, 1], DEF, 1)], unknown)], unknown));
    expect(idx.documents[0]?.occurrences).toHaveLength(1);
    expect(idx.documents[0]?.encoding).toBe('unspecified'); // field 6 absent
  });

  it('throws naming the offset on truncated input', () => {
    const whole = index([doc('a.py', [occ([0, 0, 1], DEF, 1)])]);
    expect(() => decodeScip(whole.slice(0, whole.length - 3))).toThrow(/offset \d+/);
  });

  it('refuses a malformed range', () => {
    expect(() => decodeScip(index([doc('a.py', [occ([0, 1], DEF, 1)])]))).toThrow(/range/);
  });
});

const sample: ScipIndex = {
  documents: [
    {
      path: 'pkg/a.py',
      encoding: 'utf-16',
      occurrences: [
        { line: 0, character: 6, symbol: 'py pkg `pkg.a`/A#', roles: 1 },
        { line: 3, character: 4, symbol: 'py pkg `pkg.a`/f().', roles: 1 },
        { line: 5, character: 4, symbol: 'local 0', roles: 1 },
        { line: 6, character: 0, symbol: 'py pkg `pkg.a`/A#', roles: 0 },
        { line: 7, character: 0, symbol: 'py stdlib `os`/path.', roles: 0 }, // external
      ],
    },
    {
      path: 'pkg/b.py',
      encoding: 'utf-16',
      occurrences: [{ line: 2, character: 9, symbol: 'py pkg `pkg.a`/f().', roles: 0 }],
    },
  ],
};

describe('lspEncoding', () => {
  const d = (encoding: ScipDocument['encoding']): ScipDocument => ({
    path: 'a.py',
    encoding,
    occurrences: [],
  });
  it('reads unspecified as UTF-16 and refuses a mix', () => {
    expect(lspEncoding([d('unspecified'), d('utf-16')])).toBe('utf-16');
    expect(lspEncoding([d('utf-8')])).toBe('utf-8');
    expect(() => lspEncoding([d('utf-8'), d('unspecified')])).toThrow(/utf-8 \+ utf-16/);
  });
});

describe('rebase', () => {
  it('requires corpus-relative document names with or without project metadata', () => {
    const documents = [
      { ...(sample.documents[0] as ScipDocument), path: join(tmpdir(), 'absolute.py') },
    ];
    expect(() => rebase({ documents }, tmpdir())).toThrow(/Invalid SCIP document path/);
    expect(() =>
      rebase({ documents, projectRoot: pathToFileURL(tmpdir()).href }, tmpdir()),
    ).toThrow(/Invalid SCIP document path/);
  });

  it('prefixes paths with the project root below the tree, and refuses one outside it', () => {
    const root = mkdtempSync(join(tmpdir(), 'scip-rebase-'));
    try {
      mkdirSync(join(root, 'pkg'));
      const idx = { ...sample, projectRoot: pathToFileURL(join(root, 'pkg')).href };
      expect(rebase(idx, root).documents.map((d) => d.path)).toEqual([
        'pkg/pkg/a.py',
        'pkg/pkg/b.py',
      ]);
      expect(rebase(sample, root)).toBe(sample);
      expect(() => rebase({ ...sample, projectRoot: pathToFileURL(tmpdir()).href }, root)).toThrow(
        /outside/,
      );
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });
});

it('requires one indexed document for every pinned source before scoring', async () => {
  const root = mkdtempSync(join(tmpdir(), 'ulsp-scip-coverage-'));
  try {
    mkdirSync(join(root, 'pkg'));
    await Bun.write(join(root, 'pkg/a.py'), 'def a(): pass\n');
    await Bun.write(join(root, 'pkg/b.py'), 'def b(): pass\n');
    const files = ['pkg/a.py', 'pkg/b.py', 'other.py'];
    const validate = (documents: ScipDocument[]) =>
      assertDocumentCoverage({ documents }, root, files, ['--target-only', 'pkg'], ['python']);
    expect(() => validate(sample.documents.slice(0, 1))).toThrow(/omitted 1.*pkg\/b.py/);
    expect(() => validate(sample.documents)).not.toThrow();
    expect(() => validate([...sample.documents, sample.documents[0] as ScipDocument])).toThrow(
      /duplicate/,
    );
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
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
            { line: 1, character: 0, symbol: 'py p `m`/g().', roles: 1 },
            { line: 4, character: 0, symbol: 'py p `m`/g().', roles: 1 },
            { line: 9, character: 2, symbol: 'py p `m`/g().', roles: 0 },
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
            { line: 1, character: 0, symbol: 'py p `m`/g().', roles: 1 },
            { line: 4, character: 0, symbol: 'py p `m`/g().', roles: 1 },
            { line: 8, character: 2, symbol: 'py p `m`/g().', roles: 0 },
            { line: 9, character: 2, symbol: 'py p `m`/g().', roles: 0 },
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
            { line: 2, character: 4, symbol: 'py p `k`/f().', roles: 1 },
            { line: 2, character: 6, symbol: 'py p `k`/f().(x)', roles: 1 },
            { line: 3, character: 0, symbol: 'py p `k`/T#', roles: 1 },
            { line: 5, character: 8, symbol: 'py p `k`/T#', roles: 0 },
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
  const at = (r: number, p: number, sampled = 5) => ({
    byKind: {},
    definitionsByKind: {},
    definitions: { truth: 1, answered: 1, matched: 1, recall: r, precision: p },
    references: { truth: sampled, answered: 1, matched: 1, recall: r, precision: p },
  });

  it('passes within one point of the baseline and fails past it, naming the metric', () => {
    const base = { recall: 0.8, precision: 0.9 };
    const baseline = { definitions: base, references: base };
    expect(gate(at(0.795, 0.895), { refs: 5, ...baseline })).toEqual([]);
    const bad = gate(at(0.78, 0.9), { refs: 5, ...baseline });
    expect(bad).toHaveLength(2);
    expect(bad[0]).toContain('definitions.recall');
  });

  // A smaller sample is a different measurement: one right answer out of one
  // must not stand in for the 2,000-reference baseline. The size compared is
  // the sample actually scored, not the --refs asked for: an index with 1,999
  // references asked for 2,000 still yields 1,999.
  it("refuses to compare a sample size other than the baseline's, counting what was scored", () => {
    const base = { recall: 0.8, precision: 0.9 };
    const baseline = { refs: 2000, definitions: base, references: base };
    expect(gate(at(1, 1, 2000), baseline)).toEqual([]);
    const refused = gate(at(1, 1, 1), baseline);
    expect(refused).toHaveLength(1);
    expect(refused[0]).toContain('--refs 2000');
    const short = gate(at(1, 1, 1999), baseline);
    expect(short).toHaveLength(1);
    expect(short[0]).toContain('scored 1999');
  });
});

describe('the checked-in baseline', () => {
  it('has a complete row for exactly the manifest rows that pin a SCIP indexer', async () => {
    const pinned = (await loadManifest()).repos.filter((r) => r.scip).map((r) => r.name);
    const base = (await Bun.file(join(REPO_ROOT, BASELINE)).json()) as Record<string, unknown>;
    expect(Object.keys(base).filter((k) => k !== 'comment')).toEqual(pinned);
    for (const name of pinned) {
      const b = base[name] as Baseline;
      expect(Number.isInteger(b.refs) && b.refs > 0).toBe(true);
      for (const part of ['definitions', 'references'] as const)
        for (const m of ['recall', 'precision'] as const) expect(b[part][m]).toBeWithin(0, 1.0001);
    }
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
