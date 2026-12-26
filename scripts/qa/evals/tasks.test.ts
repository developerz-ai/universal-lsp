import { describe, expect, it } from 'bun:test';
import { readdirSync, rmSync } from 'node:fs';
import { join } from 'node:path';

import { scratchDir } from '../../lib/scratch.ts';
import { REPO_ROOT } from '../lib/paths.ts';
import { fileDigests } from '../lib/workspace.ts';
import { armProblem, armSetup, sessionArgv, sessionEnv } from './session.ts';
import { parseTranscript } from './suite.ts';
import {
  normalizePlace,
  parseAnswer,
  promptFor,
  score,
  summarizeTasks,
  type Task,
  type TaskRow,
  type TaskSet,
  validateTaskSet,
} from './tasks.ts';
import {
  loadTaskSets,
  pool,
  requireUntouched,
  setSha256,
  type TaskReport,
  tasksMain,
} from './tasks-run.ts';
import { linesWithoutName, unlistedCallers, withFirstStatement } from './truth.ts';

const callers: Task = {
  id: 'c',
  kind: 'callers',
  question: 'Who calls f?',
  truth: ['a.rb:1', 'a.rb:9', 'b.rb:3', 'b.rb:4'],
  method: { file: 'a.rb', line: 5, name: 'f' },
};
const unused: Task = { id: 'u', kind: 'unused', question: 'Is f used?', truth: [] };

describe('scoring', () => {
  it('counts what a list missed and what it made up', () => {
    const v = score(callers, ['a.rb:1', 'b.rb:3', 'z.rb:7', 'b.rb:3']);
    expect(v).toEqual({
      right: false,
      precision: 2 / 3,
      recall: 1 / 2,
      missed: ['a.rb:9', 'b.rb:4'],
      extra: ['z.rb:7'],
    });
  });
  it('is right for the whole truth in any order, and for nothing more', () => {
    expect(score(callers, callers.truth.toReversed()).right).toBe(true);
    const more = score(callers, [...callers.truth, 'z.rb:1']);
    expect([more.right, more.recall, more.precision]).toEqual([false, 1, 4 / 5]);
  });
  it('gives no answer a zero, not a gap in the mean', () => {
    const v = score(callers, null);
    expect([v.right, v.precision, v.recall]).toEqual([false, 0, 0]);
    expect(v.missed).toEqual(callers.truth);
  });
  it('neither rewards nor punishes a file that fails whatever the change', () => {
    const t: Task = { ...callers, kind: 'tests', truth: ['t/a.rb'] };
    expect(score(t, ['t/a.rb', 't/broken.rb'], ['t/broken.rb']).right).toBe(true);
    expect(score(t, ['t/a.rb', 't/broken.rb']).right).toBe(false);
  });
  it('takes any accepted line of a definition, and only one', () => {
    const t: Task = { id: 'd', kind: 'definition', question: '?', truth: ['a.rb:1', 'a.rb:2'] };
    expect(score(t, ['a.rb:2'])).toMatchObject({ right: true, missed: [], precision: null });
    expect(score(t, ['a.rb:1', 'a.rb:2']).right).toBe(false);
    expect(score(t, ['a.rb:3'])).toMatchObject({ right: false, extra: ['a.rb:3'] });
  });
  it('wants a real use, not a guess, for a method that is used', () => {
    expect(score(unused, ['unused']).right).toBe(true);
    expect(score(unused, ['a.rb:4'])).toMatchObject({ right: false, missed: ['unused'] });
    const used: Task = { ...unused, truth: ['a.rb:4', 'a.rb:8'] };
    expect(score(used, ['a.rb:8']).right).toBe(true);
    expect(score(used, ['a.rb:9']).right).toBe(false);
    expect(score(used, ['unused']).right).toBe(false);
  });
});

describe('answers', () => {
  it('reads the last answer object of a reply', () => {
    const reply =
      'First {"answer": ["x"]}, no:\n```json\n{ "answer": ["a}b.rb:1", "c.rb:2"] }\n```\nDone.';
    expect(parseAnswer(reply)).toEqual(['a}b.rb:1', 'c.rb:2']);
    expect(parseAnswer('{"answer": "unused"}')).toEqual(['unused']);
    expect(parseAnswer('{"answer": []}')).toEqual([]);
  });
  it('says null for no answer, half an answer and one of another shape', () => {
    for (const r of [
      '',
      'It is unused.',
      '{"answer": ["a.rb:1"',
      '{"answer": [1]}',
      '{"answer": null}',
    ])
      expect(parseAnswer(r)).toBeNull();
  });
  it('brings the ways to write a place to one', () => {
    for (const p of [
      'a/b.rb:12',
      './a/b.rb:12:5',
      '/copy/a/b.rb:12-14',
      '`a/b.rb#L12`',
      'a/b.rb:12 ',
    ])
      expect(normalizePlace(p, '/copy')).toBe('a/b.rb:12');
    expect(normalizePlace('/copy/test/spec_a.rb', '/copy')).toBe('test/spec_a.rb');
  });
  it('asks for the shape the parser reads, and names no tool', () => {
    for (const kind of ['tests', 'callers', 'definition', 'unused'] as const) {
      const prompt = promptFor({ ...callers, kind });
      expect(prompt).toContain('{"answer": ');
      expect(prompt).not.toMatch(/ulsp|grep|mcp/i);
    }
  });
});

describe('task set validation', () => {
  const corpus = [
    { name: 'r', url: 'u', tag: 't', commit: 'a'.repeat(40), sha256: '', languages: [] },
  ];
  const set = (o: Partial<TaskSet> = {}): TaskSet => ({
    name: 'r',
    repo: `r@${'a'.repeat(12)}`,
    tests: {
      files: 't/*',
      prepare: [],
      run: ['ruby', '{file}'],
      failingBefore: [],
      break: 'raise',
      record: 'p',
    },
    tasks: [callers, unused],
    ...o,
  });
  const errors = (o: Partial<TaskSet>) => validateTaskSet(set(o), corpus).join('\n');
  it('accepts a sound set', () => expect(errors({})).toBe(''));
  it('refuses a set written for another commit', () => {
    expect(errors({ repo: 'r@bbbbbbbbbbbb' })).toContain('verify every truth anew');
    expect(errors({ repo: 'x@bbbbbbbbbbbb' })).toContain('not a pinned row');
  });
  it('refuses truths that could never be scored', () => {
    const one = (t: Partial<Task>) => errors({ tasks: [{ ...callers, ...t }] });
    expect(one({ truth: [] })).toContain('only an unused method');
    expect(one({ truth: ['a.rb'] })).toContain('is not path:line');
    expect(one({ truth: ['a.rb:1', 'a.rb:1'] })).toContain('listed twice');
    expect(one({ scope: '^b' })).toContain('a.rb:1 is out of scope');
    expect(one({ kind: 'tests', method: undefined })).toContain('no method to break');
    expect(errors({ tasks: [callers, callers] })).toContain('duplicate id');
  });
});

describe('the truth from running code', () => {
  const source = 'class A\n  def f(a,\n        b)\n    g\n  end\n  f\nend\n';
  it('puts the statement first in the body, below a signature of several lines', () => {
    const m = { file: 'a.rb', line: 2, opens: 3, name: 'f' };
    expect(withFirstStatement(source, m, 'raise').split('\n')[3]).toBe('raise');
    expect(() => withFirstStatement(source, { ...m, line: 4 }, 'raise')).toThrow(
      'does not define f',
    );
  });
  it('finds a running caller the truth lacks, through the lines the recording added', () => {
    // Statements went in below lines 5 and 7 of a.rb: line 9 now runs as 11, line 6 as 7.
    const inserted = new Map([['a.rb', [7, 5]]]);
    const seen = ['/copy/a.rb:1', '/copy/a.rb:11', './b.rb:3', '/gems/x.rb:2', '(erb):4'];
    expect(unlistedCallers(callers, seen, '/copy', inserted)).toEqual([]);
    expect(unlistedCallers(callers, [...seen, 'a.rb:7'], '/copy', inserted)).toEqual(['a.rb:6']);
    expect(unlistedCallers(callers, ['a.rb:8'], '/copy', inserted)).toEqual(['a.rb:7']);
    const scoped = { ...callers, scope: '^b' };
    expect(unlistedCallers(scoped, ['a.rb:7'], '/copy', inserted)).toEqual([]);
  });
  it('finds a truth line that does not hold the name', () => {
    const lineAt = (p: string) => (p === 'a.rb:9' ? 'g(1)' : 'f(1)');
    expect(linesWithoutName(callers, lineAt)).toEqual(['a.rb:9']);
    expect(linesWithoutName({ ...callers, aliases: ['g'] }, lineAt)).toEqual([]);
  });
});

describe('the arms', () => {
  const session = (tools: string[]) =>
    parseTranscript(JSON.stringify({ type: 'system', subtype: 'init', tools }), 1, null);
  it('shuts the user’s settings, other servers and every other built-in out', () => {
    const argv = sessionArgv(armSetup('ulsp', '/b/ulsp', '/c'), '/m.json', 'Q', { maxTurns: 9 });
    const after = (flag: string) => argv[argv.indexOf(flag) + 1];
    expect(argv).toContain('--strict-mcp-config');
    expect(after('--setting-sources')).toBe('');
    expect(after('--tools')).toBe('Read,Grep,Glob,ToolSearch');
    expect(after('--allowedTools')).toBe('Read,Grep,Glob,ToolSearch,mcp__ulsp');
    expect(after('--max-turns')).toBe('9');
  });
  it('drops what a parent session set, and keeps the login', () => {
    const env = { CLAUDECODE: '1', CLAUDE_EFFORT: 'max', CLAUDE_CODE_SESSION_ID: 'x', PATH: '/' };
    const dropped = sessionEnv({ ...env, CLAUDE_CONFIG_DIR: '/c', CLAUDE_CODE_OAUTH_TOKEN: 't' });
    expect(Object.keys(dropped).sort()).toEqual([
      'CLAUDECODE',
      'CLAUDE_CODE_SESSION_ID',
      'CLAUDE_EFFORT',
    ]);
  });
  it('refuses a session that had other tools than its arm', () => {
    expect(armProblem('grep-baseline', session(['Read', 'Grep', 'Glob']))).toBeNull();
    expect(armProblem('grep-baseline', session(['Read', 'mcp__ulsp__explore']))).toContain('MCP');
    expect(armProblem('grep-baseline', session(['Read', 'Bash']))).toContain('Bash');
    expect(armProblem('ulsp', session(['Read', 'mcp__ulsp__explore']))).toBeNull();
    expect(armProblem('ulsp', session(['Read']))).toContain('no tool');
    expect(armProblem('ulsp', session(['mcp__ulsp__explore', 'mcp__x__y']))).toContain('mcp__x__y');
    expect(armProblem('ulsp', session([]))).toContain('never started');
  });
});

it('runs a pool with no more jobs than it may, and stops at the first failure', async () => {
  let live = 0;
  let most = 0;
  const seen: number[] = [];
  const work = async (n: number) => {
    most = Math.max(most, ++live);
    await Bun.sleep(1);
    seen.push(n);
    live--;
  };
  await pool([1, 2, 3, 4, 5], 2, work);
  expect([most, seen.toSorted()]).toEqual([2, [1, 2, 3, 4, 5]]);
  const started: number[] = [];
  const failing = pool([1, 2, 3], 1, async (n) => {
    started.push(n);
    throw new Error('no');
  });
  await expect(failing).rejects.toThrow('no');
  expect(started).toEqual([1]);
});

it('ends after a failure only when the runs that had begun are done: they are paid for', async () => {
  const done: number[] = [];
  const failing = pool([1, 2, 3], 2, async (n) => {
    if (n === 1) throw new Error('no');
    await Bun.sleep(20);
    done.push(n);
  });
  await expect(failing).rejects.toThrow('no');
  expect(done).toEqual([2]);
});

it('takes no answer from a copy that an agent changed, and names the file', async () => {
  using scratch = scratchDir('agent-eval-test-');
  const root = scratch.dir;
  await Bun.write(join(root, 'a.rb'), 'def f; end');
  await Bun.write(join(root, 'build/b.rb'), 'f'); // no walk goes there: known by the list
  const files = ['a.rb', 'build/b.rb'];
  const copy = { root, digests: await fileDigests(root, files) };
  await requireUntouched('k', copy, files);

  await Bun.write(join(root, 'new.rb'), '');
  await expect(requireUntouched('k', copy, files)).rejects.toThrow('k: new.rb changed');
  rmSync(join(root, 'new.rb'));
  await Bun.write(join(root, 'a.rb'), 'def g; end');
  rmSync(join(root, 'build/b.rb'));
  await expect(requireUntouched('k', copy, files)).rejects.toThrow('k: a.rb, build/b.rb changed');
});

it('calls no model in CI, for an unknown task, or without being told which', async () => {
  const ci = process.env.CI;
  try {
    process.env.CI = 'true';
    await expect(tasksMain(['--model', 'm'])).rejects.toThrow('never in CI');
    delete process.env.CI;
    await expect(tasksMain([])).rejects.toThrow('--model names what to measure');
    await expect(tasksMain(['--task', 'nope', '--model', 'm'])).rejects.toThrow('no task nope');
    await expect(tasksMain(['--arm', 'nope', '--model', 'm'])).rejects.toThrow('--arm takes');
  } finally {
    if (ci === undefined) delete process.env.CI;
    else process.env.CI = ci;
  }
});

describe('the checked-in sets and results', () => {
  it('are valid, and their questions name no line of the answer', async () => {
    const sets = await loadTaskSets();
    expect(sets.length).toBeGreaterThan(0);
    for (const t of sets.flatMap((s) => s.tasks)) {
      const said = t.truth.filter((x) => t.question.includes(x));
      expect(said).toEqual([]);
    }
  });
  it('are what the pages say, with every repository to fetch', async () => {
    const page = await Bun.file(join(REPO_ROOT, 'docs/engine/evals.md')).text();
    const sets = (await loadTaskSets()).map((s) => ({
      ...s,
      repo: s.repo.split('@')[0] as string,
    }));
    const rows = [...page.matchAll(/^\| `([\w-]+)` +\| ([\w-]+) +\| (\d+) +\|$/gm)];
    expect(rows.map((row) => row.slice(1).join(' '))).toEqual(
      sets.map((s) => `${s.name} ${s.repo} ${s.tasks.length}`),
    );
    const repos = [...new Set(sets.map((s) => s.repo))];
    expect(page).toContain(`\nbin/qa corpus fetch ${repos.join(' ')}\n`);
    const layers = await Bun.file(join(REPO_ROOT, 'docs/engine/real-projects.md')).text();
    expect(layers).toContain(`| ${repos.join(', ')}: truths taken`);
  });
  it('hold verdicts the checker still gives', async () => {
    const dir = join(REPO_ROOT, 'evals/results');
    const sets = new Map((await loadTaskSets()).map((s) => [s.name, s]));
    // `<date>-ulsp-<version>.json` is a run of the tasks; a suite's own file is named after it.
    for (const file of readdirSync(dir).filter((name) => /^\d/.test(name))) {
      const report = (await Bun.file(join(dir, file)).json()) as TaskReport;
      expect(report.rows.length).toBeGreaterThan(0);
      for (const [name, hash] of Object.entries(report.sets)) {
        // A set that changed since keeps its old results; they are not of this truth.
        if (hash !== (await setSha256(name))) continue;
        const set = sets.get(name) as TaskSet;
        for (const row of report.rows.filter((r) => r.set === name)) {
          const task = set.tasks.find((t) => t.id === row.task) as Task;
          const ignore = task.kind === 'tests' ? set.tests.failingBefore : [];
          expect(row).toMatchObject(score(task, row.answer, ignore) as unknown as TaskRow);
        }
      }
    }
  });
});

it('sums up per group and arm: right answers, means of lists and of costs', () => {
  const row = (o: Partial<TaskRow>): TaskRow => ({
    set: 's',
    task: 't',
    kind: 'callers',
    model: 'm',
    arm: 'ulsp',
    run: 1,
    answer: [],
    ended: 'success',
    calls: { Read: 2, mcp__ulsp__explore: 1 },
    inputTokens: 100,
    cacheReadTokens: 50,
    outputTokens: 10,
    costUsd: 0.5,
    wallMs: 1000,
    ...score(callers, callers.truth),
    ...o,
  });
  const rows = [
    row({}),
    row({ run: 2, ...score(callers, ['a.rb:1']), cacheReadTokens: 90 }),
    row({ task: 'u', kind: 'unused', ...score(unused, ['unused']) }),
    row({ arm: 'grep-baseline', costUsd: null, calls: { Grep: 4 } }),
  ];
  const [grep, ulsp] = summarizeTasks(rows, (r) => r.set);
  expect(ulsp).toEqual({
    group: 's',
    arm: 'ulsp',
    runs: 3,
    right: 2,
    asked: 3,
    precision: 1,
    recall: (1 + 1 / 4) / 2,
    calls: 3,
    contextTokens: (150 + 190 + 150) / 3,
    outputTokens: 10,
    wallMs: 1000,
    costUsd: 0.5,
  });
  expect(grep).toMatchObject({ arm: 'grep-baseline', runs: 1, calls: 4, asked: 0, costUsd: null });
  const cut = [row({ costUsd: 0.5 }), row({ run: 2, ended: 'timeout', costUsd: null })];
  expect(summarizeTasks(cut, (r) => r.set)[0]?.costUsd).toBe(0.5);
});
