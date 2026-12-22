import { describe, expect, it } from 'bun:test';
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../../lib/cmd.ts';
import { REPO_ROOT } from '../lib/paths.ts';
import {
  type ArmResult,
  answerKeyPaths,
  exploreFailure,
  filesToRead,
  grepEvent,
  missingFacts,
  parseRgCount,
  READ_LINE_CHARS,
  readLines,
  readView,
  repoRelative,
  rgFailure,
  summarize,
  type TaskSet,
  tokens,
  validateTaskSet,
} from './offline.ts';

const set = (o: Partial<TaskSet> = {}): TaskSet => ({
  name: 'self',
  repo: 'self',
  tasks: [{ id: 't1', kind: 'definition', query: 'Foo', grep: '\\bFoo\\b', expect: ['a.ts'] }],
  ...o,
});

describe('task sets', () => {
  it('accepts a well-formed set', () => {
    expect(validateTaskSet(set())).toEqual([]);
  });
  it('rejects bad ids, kinds, regexes, empty facts and duplicates', () => {
    const errs = validateTaskSet(
      set({
        name: 'Bad Name',
        tasks: [
          { id: 'x', kind: 'nope' as 'definition', query: 'q', grep: '(?i)ok', expect: ['a'] },
          { id: 'x', kind: 'concept', query: ' ', grep: 'g', expect: [''] },
        ],
      }),
    ).join('\n');
    for (const needle of ['name must', 'kind must', 'duplicate', 'empty query']) {
      expect(errs).toContain(needle);
    }
    expect(errs).toContain('non-empty fact');
  });
  it('every checked-in set under bench/evals/tasks is valid', async () => {
    const dir = join(REPO_ROOT, 'bench/evals/tasks');
    const files = readdirSync(dir).filter((f) => f.endsWith('.json'));
    expect(files.length).toBeGreaterThan(0);
    for (const f of files) {
      const s = (await Bun.file(join(dir, f)).json()) as TaskSet;
      expect(`${s.name}.json`).toBe(f);
      expect(validateTaskSet(s)).toEqual([]);
      expect(s.tasks.length).toBeGreaterThanOrEqual(8);
    }
  });
  it('every fact of the self set is still true of this tree', async () => {
    // Code moves; a stale fact scores every arm wrong. A path fact must exist, a
    // text fact must occur in a tracked file outside the answer key.
    const self = JSON.parse(readFileSync(join(REPO_ROOT, 'bench/evals/tasks/self.json'), 'utf8'));
    const facts = (self as TaskSet).tasks.flatMap((t) =>
      t.expect.map((fact) => ({ id: t.id, fact })),
    );
    const isPath = (fact: string) => /^[\w./-]+\.\w+$/.test(fact);
    const texts = facts.map((f) => f.fact).filter((fact) => !isPath(fact));
    // One search for all of them: every line that holds any.
    const { code, stdout } = await run([
      'git',
      '-C',
      REPO_ROOT,
      'grep',
      '-hF',
      ...texts.flatMap((fact) => ['-e', fact]),
      '--',
      '.',
      ':!bench/evals',
      ':!docs/engine/evals.md',
    ]);
    expect(code).toBe(0);
    const stale = facts
      .filter(({ fact }) =>
        isPath(fact) ? !existsSync(join(REPO_ROOT, fact)) : !stdout.includes(fact),
      )
      .map(({ id, fact }) => `${id}: ${fact}`);
    expect(stale).toEqual([]);
  });
});

describe('scoring', () => {
  it('counts tokens as bytes / 3.6, rounded up', () => {
    expect(tokens('')).toBe(0);
    expect(tokens('abcd')).toBe(2);
    expect(tokens('é')).toBe(1); // two bytes
  });
  it('names the facts an answer lacks', () => {
    expect(missingFacts('a.ts:3 class Foo', ['a.ts', 'class Foo'])).toEqual([]);
    expect(missingFacts('a.ts', ['a.ts', 'class Foo'])).toEqual(['class Foo']);
  });
});

describe('the grep-read agent', () => {
  it('reads the files with the most matches first, ties in path order', () => {
    const rg = './b.ts\x002\n./a.ts\x002\n./c.ts\x009\n./d.ts\x001\n';
    expect(filesToRead(parseRgCount(rg), 3)).toEqual(['c.ts', 'a.ts', 'b.ts']);
    expect(filesToRead(parseRgCount(''), 5)).toEqual([]);
  });
  it('keeps a colon or a newline inside a path', () => {
    expect(parseRgCount('x:y.ts\x004\n./two\nlines.ts\x001\n')).toEqual([
      { path: 'x:y.ts', count: 4 },
      { path: 'two\nlines.ts', count: 1 },
    ]);
  });
  it('sees what Read shows: numbered lines, capped', () => {
    expect(readView('a.ts', 'one\ntwo\n')).toBe('a.ts\n     1\tone\n     2\ttwo\n');
    expect(readView('a.ts', 'x\ny\nz', 2)).toBe('a.ts\n     1\tx\n     2\ty\n');
    const long = readView('a.ts', 'y'.repeat(READ_LINE_CHARS + 50));
    expect(long).toBe(`a.ts\n     1\t${'y'.repeat(READ_LINE_CHARS)}\n`);
  });
  it('reads lines from chunks without holding a long line', () => {
    expect(readLines(['ab', 'c\nde', 'f\n'])).toBe('abc\ndef\n');
    expect(readLines(['x'.repeat(10), 'y\ndef(\n'], 2000, 4)).toBe('xxxx\ndef(\n');
    expect(readLines(['1\n2\n3\n'], 2)).toBe('1\n2\n');
    expect(readLines([''])).toBe('');
    expect(readLines(['tail'])).toBe('tail\n');
  });
  it('a task file inside the measured repo is part of the answer key', () => {
    expect(answerKeyPaths(['fixtures/eval.json', 'src/a.ts'], ['fixtures/eval.json'])).toEqual([
      'fixtures/eval.json',
    ]);
  });
  it('knows which task files lie inside the measured repo', () => {
    expect(
      repoRelative('/w/repo', [
        '/w/repo/..eval.json',
        '/w/repo/fixtures/a.json',
        '/w/other.json',
        '/w/repo-2/x.json',
      ]),
    ).toEqual(['..eval.json', 'fixtures/a.json']);
  });
  it('never searches the answer key', () => {
    expect(
      answerKeyPaths([
        'bench/evals/tasks/self.json',
        'bench/evals/run.ts',
        'docs/engine/evals.md',
        'docs/engine/mcp.md',
        'engine/src/a.cpp',
      ]),
    ).toEqual(['bench/evals/tasks/self.json', 'bench/evals/run.ts', 'docs/engine/evals.md']);
  });
  it('a broken search or explore is a failure, a no-match is a miss', () => {
    expect(rgFailure(0, '', 'x')).toBeNull();
    expect(rgFailure(1, '', 'x')).toBeNull();
    expect(rgFailure(2, 'regex parse error', '(a)\\1')).toContain('regex parse error');
    expect(exploreFailure('ulsp', 0, '')).toBeNull();
    expect(exploreFailure('ulsp', 1, '')).toBeNull();
    expect(exploreFailure('ulsp', 3, 'no index')).toContain('exited 3: no index');
    expect(exploreFailure('codegraph', 1, 'boom')).toContain('codegraph explore exited 1');
  });
});

describe('summaries', () => {
  const r = (arm: ArmResult['arm'], calls: number, output: string, missing: string[] = []) =>
    ({ set: 's', task: 't', arm, calls, output, wallMs: 10, missing }) as ArmResult;
  it('aggregates per arm and skips arms that did not run', () => {
    const rows = [
      r('grep-read', 6, 'x'.repeat(36_000)),
      r('grep-read', 4, 'x'.repeat(3600), ['f']),
      r('ulsp', 1, 'x'.repeat(7200)),
      { ...r('codegraph', 0, ''), skipped: 'not installed' },
    ];
    const s = summarize(rows);
    expect(s.map((x) => x.arm)).toEqual(['grep-read', 'ulsp']);
    const grep = s[0];
    expect(grep?.answered).toBe(1);
    expect(grep?.meanCalls).toBe(5);
    expect(grep?.totalTokens).toBe(11_000);
    expect(grep?.tokensPerAnswer).toBe(11_000);
    expect(s[1]?.tokensPerAnswer).toBe(2000);
  });
  it('a hook event is the PreToolUse shape', () => {
    const e = JSON.parse(grepEvent('\\bFoo\\b', '/w'));
    expect(e.tool_name).toBe('Grep');
    expect(e.tool_input.pattern).toBe('\\bFoo\\b');
    expect(e.cwd).toBe('/w');
  });
});
