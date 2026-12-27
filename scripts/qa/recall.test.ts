import { describe, expect, it, test } from 'bun:test';
import { chmodSync, mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { scratchDir } from '../lib/scratch.ts';
import type { Ctx } from './lib/ulsp.ts';
import {
  type Answer,
  calledAt,
  judge,
  mainSources,
  questions,
  recall,
  recallOf,
  recallTable,
} from './recall.ts';

const answer = (over: Partial<Answer>): Answer => ({
  ...{ name: 'fixedZone', home: 'zone.rs', files: ['a.rs', 'b.rs'], free: true },
  ...{ found: ['a.rs'], proven: [], byDefault: [], missed: ['b.rs'], otherUse: [], noUse: [] },
  ...over,
});

describe('what is asked', () => {
  it('reads the files of the commonest language, and those that call it by name', () => {
    expect(mainSources(['a.kt', 'b.java', 'c.py', 'd.md'])).toEqual(['a.kt', 'b.java']);
    expect(() => mainSources(['a.md'])).toThrow('no file in a language');
  });

  it('is the free functions called from the most files, then as many methods', () => {
    const call = (name: string) => `fn main() { ${name}(); }\n`;
    const sources = new Map([
      ['home.rs', 'fn often_used() {}\nfn once_used() {}\nfn on_value() {}\n'],
      ['a.rs', `${call('often_used')}fn m(x: X) { x.on_value(); }\n`],
      ['b.rs', call('often_used')],
      ['c.rs', call('once_used')],
    ]);
    const asked = (names: number) => questions(sources, names).map(({ name }) => name);
    expect(asked(1)).toEqual(['often_used', 'on_value']);
    expect(asked(9)).toEqual(['often_used', 'once_used', 'on_value']);
  });
});

describe('how an answer is judged', () => {
  it('counts files of the calls alone, and tells another use from none', () => {
    const got = judge(
      { name: 'fixedZone', home: 'zone.rs', files: ['a.rs', 'b.rs', 'c.rs'], free: true },
      { files: ['a.rs', 'b.rs', 'import.rs', 'wrong.rs'], proven: ['a.rs', 'wrong.rs'] },
      ['a.rs', 'import.rs'],
      (path) => path === 'import.rs',
    );
    expect(got).toMatchObject({
      ...{ found: ['a.rs', 'b.rs'], proven: ['a.rs'], byDefault: ['a.rs'], missed: ['c.rs'] },
      ...{ otherUse: ['import.rs'], noUse: ['wrong.rs'] },
    });
  });

  it('is one row for the functions and one for the methods of a repository', () => {
    const answers = [answer({}), answer({ found: ['a.rs', 'b.rs'], proven: ['a.rs'] })];
    const rows = recallTable([
      { repo: 'shop', answers: [...answers, answer({ free: false, noUse: ['x.rs'] })] },
    ]).split('\n');
    const cells = (row = '') => row.split('|').map((cell) => cell.trim());
    expect(cells(rows[2]).slice(1, -1)).toEqual([
      ...['shop', 'functions', '2', '4', '3', '1', '0', '0', '0'],
    ]);
    expect(cells(rows[3]).slice(1, -1)).toEqual([
      ...['shop', 'methods', '1', '2', '1', '0', '0', '0', '1'],
    ]);
  });
});

/** A binary that answers `relations` from `answers`: by the symbol, and `+` with the heuristic. */
function fakeUlsp(answers: Record<string, unknown>): Ctx {
  const scratch = scratchDir('qa-recall-').dir;
  const root = join(scratch, 'src');
  mkdirSync(root);
  writeFileSync(join(scratch, 'answers.json'), JSON.stringify(answers));
  const bin = join(scratch, 'ulsp');
  writeFileSync(
    bin,
    `#!/usr/bin/env bun
const args = process.argv.slice(2);
const symbol =
  args[0] === 'init'
    ? 'init'
    : args[args.indexOf('--root') + 2] + (args.includes('--allow-heuristic') ? '+' : '');
const answer = (await Bun.file(${JSON.stringify(join(scratch, 'answers.json'))}).json())[symbol];
console.log(JSON.stringify(answer));
process.exit(answer.status === 'ok' ? 0 : 2);
`,
  );
  chmodSync(bin, 0o755);
  writeFileSync(join(root, 'zone.rs'), 'mod fixed_zone;\nfn fixed_zone() {}\n');
  writeFileSync(join(root, 'a.rs'), 'fn a() { fixed_zone(); }\n');
  writeFileSync(join(root, 'b.rs'), 'fn b() { fixed_zone(); }\n');
  writeFileSync(join(root, 'c.rs'), '// fixed_zone is not used\n');
  writeFileSync(join(root, 'd.rs'), 'fn d() {}\n');
  return { bin, root, cacheHome: join(scratch, 'xdg'), scratch, timeoutMs: 60_000 };
}

const uses = (...found: [string, string][]) => ({
  status: 'ok',
  summary: '',
  data: {
    index: { pending_files: 0 },
    incoming: found.map(([path, provenance]) => ({ path, provenance })),
  },
});

test('asks by handle where the name stands for a module too, and reads both answers', async () => {
  const ambiguous = {
    status: 'usage',
    summary: '',
    data: {
      candidates: [
        { path: 'zone.rs', kind: 'module', handle: '#mod' },
        { path: 'zone.rs', kind: 'function', handle: '#fn' },
      ],
    },
  };
  const ctx = fakeUlsp({
    ...{ fixed_zone: ambiguous, 'fixed_zone+': ambiguous },
    '#fn': uses(['a.rs', 'resolved']),
    '#fn+': uses(['a.rs', 'resolved'], ['c.rs', 'heuristic'], ['d.rs', 'heuristic']),
  });
  const { answers } = await recall('shop', ctx, ['zone.rs', 'a.rs', 'b.rs', 'c.rs', 'd.rs'], 5);
  expect(answers).toEqual([
    {
      ...{ name: 'fixed_zone', home: 'zone.rs', files: ['a.rs', 'b.rs'], free: true },
      ...{ found: ['a.rs'], proven: ['a.rs'], byDefault: ['a.rs'], missed: ['b.rs'] },
      ...{ otherUse: ['c.rs'], noUse: ['d.rs'] }, // a comment is a use, no call
    },
  ]);
});

test('the copy that is indexed stays until the last question is answered', async () => {
  const answers = { fixed_zone: uses(), 'fixed_zone+': uses(['a.rs', 'heuristic']) };
  const { bin, root } = fakeUlsp({ ...answers, init: { status: 'ok', summary: '', data: {} } });
  const before = process.env['ULSP_BIN'];
  process.env['ULSP_BIN'] = bin;
  try {
    const report = await recallOf({ name: 'shop', root, pin: 'local' }, 5);
    expect(report.answers.map(({ found }) => found)).toEqual([['a.rs']]);
  } finally {
    if (before === undefined) delete process.env['ULSP_BIN'];
    else process.env['ULSP_BIN'] = before;
  }
});

it('takes the handle of the function in the file that defines it', () => {
  const symbols = [
    { path: 'other.rs', kind: 'function', handle: '#1' },
    { path: 'zone.rs', kind: 'module', handle: '#2' },
    { path: 'zone.rs', kind: 'method', handle: '#3' },
  ];
  expect(calledAt('zone.rs', symbols)).toBe('#3');
  expect(calledAt('none.rs', symbols)).toBeUndefined();
});
