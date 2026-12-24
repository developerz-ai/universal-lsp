/**
 * What makes an answer to a reference right (scip-score.ts): a definition of any symbol the
 * index has at the place that was asked, but never that place itself.
 */
import { describe, expect, it } from 'bun:test';

import type { ScipIndex } from './scip-decode.ts';
import { groundTruth, missedRefs, score } from './scip-score.ts';
import { ScipText } from './scip-text.ts';

/** For an index of no C++, whose text the score of references does not read. */
const noText = new ScipText({ documents: [] }, 'utf-16', new Map());

// An import alias and its target, or all that a macro's expansion names: the index may have
// more than one symbol at a place, and an answer to that place can be about any of them.
it('takes an answer for any symbol the index has at the place, a local of the file included', () => {
  const at = (line: number, character: number, symbol: string, roles = 0) => ({
    line,
    character,
    end: character + 1,
    symbol,
    roles,
  });
  const idx: ScipIndex = {
    documents: [
      {
        path: 'a.ts',
        encoding: 'utf-16',
        occurrences: [
          at(0, 9, 'ts p `a.ts`/f().', 1),
          at(1, 6, 'ts p `a.ts`/g.', 1),
          at(2, 6, 'local 0', 1),
          at(3, 6, 'ts p `a.ts`/h.', 1),
          at(5, 4, 'ts p `a.ts`/f().'),
          at(5, 4, 'ts p `a.ts`/g.'),
          at(5, 4, 'local 0'),
          at(6, 0, 'ts p `a.ts`/f().'),
        ],
      },
    ],
  };
  const t = groundTruth(idx);
  const run = (answer: string) => {
    const references = t.references.map((ref) => ({ ref, answers: [answer] }));
    const answers = { definitions: [], references };
    return [score(t, answers, noText), missedRefs(answers).map((m) => m.at)] as const;
  };
  const [f, missedF] = run('a.ts:0:9'); // right alone at 6:0
  expect(f).toMatchObject({ references: { truth: 3, matched: 3 }, byPlace: 1 });
  expect(missedF).toEqual([]);
  for (const other of ['a.ts:1:6', 'a.ts:2:6']) expect(run(other)[1]).toEqual(['a.ts:6:0']);
  expect(run('a.ts:3:6')[0]).toMatchObject({ references: { matched: 0 }, byPlace: 0 });
});

// `@app = app`: scip-ruby records a definition and a reference in one. With no other definition
// there is nothing to go to, so it is no question. Another one, or a read, makes it one.
it('does not ask where the index has a definition and nothing elsewhere', () => {
  const occ = (line: number, symbol: string, roles = 0) => ({
    line,
    character: 4,
    end: 8,
    symbol,
    roles,
  });
  const [app, env] = ['rb rack A#`@app`.', 'rb rack A#`@env`.'];
  const truth = groundTruth({
    documents: [
      {
        path: 'a.rb',
        encoding: 'utf-8',
        occurrences: [
          ...[occ(1, app, 1), occ(1, app)], // @app = app
          occ(4, app), // @app.call
          ...[occ(7, env, 1), occ(7, env)], // @env = env, and again in another method
          ...[occ(9, env, 1), occ(9, env)],
        ],
      },
    ],
  });
  expect(truth.references.map((r) => r.line)).toEqual([4, 7, 9]);
  expect(truth.leftOut).toBe(1);
  expect(truth.definitions).toHaveLength(3);
});

// `const f = () => <p>x</p>;`: ulsp once took the tag for a variable of a scope of its own and
// answered `</p>` with `</p>`, in hono 145 times. It must not help that the index, too, has a
// definition right there.
it('takes no answer that points back at the place it was asked from', () => {
  const occ = (line: number, character: number, symbol: string, roles = 0) => ({
    line,
    character,
    end: character + 1,
    symbol,
    roles,
  });
  const entry = 'ts p `jsx.d.ts`/IntrinsicElements#p.';
  const idx: ScipIndex = {
    documents: [
      { path: 'jsx.d.ts', encoding: 'utf-16', occurrences: [occ(1, 2, entry, 1)] },
      {
        path: 'a.tsx',
        encoding: 'utf-16',
        occurrences: [
          occ(0, 17, entry),
          occ(0, 22, entry),
          occ(0, 22, 'local 0', 1),
          occ(0, 22, 'ts p `a.tsx`/p.', 1),
        ],
      },
    ],
  };
  const truth = groundTruth(idx);
  const run = (answersAt: (at: string) => string[]) => {
    const references = truth.references.map((ref) => ({
      ref,
      answers: answersAt(`${ref.path}:${ref.line}:${ref.character}`),
    }));
    const answers = { definitions: [], references };
    const { matched } = score(truth, answers, noText).references;
    return { matched, missed: missedRefs(answers).map((m) => m.at) };
  };
  expect(run(() => ['jsx.d.ts:1:2'])).toEqual({ matched: 2, missed: [] });
  const both = ['a.tsx:0:17', 'a.tsx:0:22'];
  expect(run((at) => [at])).toEqual({ matched: 0, missed: both });
  expect(run((at) => [at, 'jsx.d.ts:9:9'])).toEqual({ matched: 0, missed: both });
  expect(run((at) => [at, 'jsx.d.ts:1:2'])).toEqual({ matched: 2, missed: [] });
});

// `EXPECT_EQ(a, f());`: scip-clang files what the expansion names where the macro is written,
// beside the macro. Only the macro's name is in the source there.
describe('a reference through a C++ macro', () => {
  const occ = (line: number, character: number, symbol: string, roles = 0) => ({
    line,
    character,
    end: character + 1,
    symbol,
    roles,
  });
  const [macro, other, fn] = ['cxx . . $ `t.h:1:9`!', 'cxx . . $ `t.h:3:9`!', 'cxx . . $ cmp(1a).'];
  const index: ScipIndex = {
    documents: [
      {
        path: 't.h',
        encoding: 'utf-8',
        occurrences: [occ(0, 8, macro, 1), occ(1, 5, fn, 1), occ(2, 8, other, 1)],
      },
      {
        path: 'a.cc',
        encoding: 'utf-8',
        occurrences: [occ(4, 2, macro), occ(4, 2, fn), occ(4, 16, fn), occ(6, 2, other)],
      },
    ],
  };
  const truth = groundTruth(index);
  const source = new Map([
    ['t.h', '#define CMP(a, b) cmp(a, b)\nbool cmp(int, int);\n#define NOP()'],
    ['a.cc', '\n\n\n\n  CMP(1, 2); // cmp(1)\n\n  NOP()'],
  ]);
  const scip = new ScipText(index, 'utf-8', source);
  /** Each reference answered with what `answer` says of its place. */
  const run = (answer: (at: string) => string[]) => {
    const references = truth.references.map((ref) => ({
      ref,
      answers: answer(`${ref.line}:${ref.character}`),
    }));
    const answers = { definitions: [], references };
    return { ...score(truth, answers, scip), missed: missedRefs(answers).map((m) => m.at) };
  };

  it('is answered by the macro, which SCIP has at that very place, or by what it names', () => {
    const [byMacro, byTarget] = ['t.h:0:8', 't.h:1:5'].map((to) =>
      run((at) => [at === '4:2' ? to : at === '4:16' ? 't.h:1:5' : 't.h:2:8']),
    );
    expect(byMacro?.references).toMatchObject({ truth: 4, answered: 4, matched: 4 });
    expect(byMacro?.missed).toEqual([]);
    expect(byTarget?.missed).toEqual([]);
    expect([byMacro?.byPlace, byTarget?.byPlace]).toEqual([1, 1]);
    // What the expansion names is written nowhere there, and the macro's own name is.
    expect([byMacro?.atName?.matched, byTarget?.atName?.matched]).toEqual([3, 2]);
  });

  it('is not answered by a place that only a macro defines something at, such as a TEST', () => {
    const test = 'cxx . . $ `S_t_Test`#';
    const documents = [
      { path: 't.h', encoding: 'utf-8' as const, occurrences: [occ(0, 8, macro, 1)] },
      {
        path: 'a.cc',
        encoding: 'utf-8' as const,
        occurrences: [occ(0, 0, macro), occ(0, 0, test, 1), occ(0, 0, test)],
      },
    ];
    const asked = groundTruth({ documents });
    const run = (answer: string) => {
      const references = asked.references.map((ref) => ({ ref, answers: [answer] }));
      return score(asked, { definitions: [], references }, scip).references;
    };
    expect(run('a.cc:0:0')).toMatchObject({ truth: 2, answered: 2, matched: 0 });
    expect(run('t.h:0:8')).toMatchObject({ truth: 2, matched: 2 });
  });

  it('is not answered by another macro, the place itself, or a macro of another place', () => {
    for (const wrong of ['t.h:2:8', 'a.cc:4:2'])
      expect(run((at) => (at === '4:2' ? [wrong] : [])).references.matched).toBe(0);
    expect(run((at) => (at === '4:16' ? ['t.h:0:8'] : [])).references.matched).toBe(0);
  });

  it('is left out of the score at the name itself, so that a miss there is not outvoted', () => {
    const s = run((at) => (at === '4:2' ? ['t.h:0:8'] : at === '4:16' ? ['t.h:9:9'] : []));
    expect(s.references).toMatchObject({ truth: 4, answered: 3, matched: 2 });
    expect(s.atName).toMatchObject({ truth: 3, answered: 2, matched: 1 });
    const ruby = groundTruth({ documents: [] });
    expect(score(ruby, { definitions: [], references: [] }, noText).atName).toBeNull();
  });
});
