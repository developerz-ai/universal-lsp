import { describe, expect, it } from 'bun:test';

import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

import { groundTruth, score, type TruthRef } from '../scip-score.ts';
import { answerLocations } from './ask.ts';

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
    const truth = groundTruth({
      documents: [
        {
          path: 'pkg/a.py',
          encoding: 'utf-16',
          occurrences: [
            { line: 0, character: 6, end: 7, symbol: 'py pkg `pkg.a`/A#', roles: 1 },
            { line: 6, character: 0, end: 1, symbol: 'py pkg `pkg.a`/A#', roles: 0 },
          ],
        },
      ],
    });
    const ref = truth.references[0] as TruthRef;
    const s = score(truth, { definitions: [], references: [{ ref, answers: got }] });
    expect(s.references.answered).toBe(1);
    expect(s.references.matched).toBe(0);
  });
});
