/**
 * A committed model-in-the-loop run is evidence only when both arms answered
 * every case of the suite and the verdicts are the suite's own exact checks
 * applied to the recorded answers. A gitignored `tmp/qa/<date>` report, or a
 * fixture whose rows were written by hand, is not a result: this pins
 * evals/results/sidekiq-agent.json to the suite it claims to grade.
 */
import { describe, expect, it } from 'bun:test';
import { existsSync } from 'node:fs';
import { join } from 'node:path';

import { REPO_ROOT } from '../../lib/git.ts';
import { loadSuites } from './run.ts';
import {
  type EvalCase,
  exactFailures,
  gradeExact,
  isNonblankAnswer,
  resultTotals,
  validateSuite,
} from './suite.ts';

const RESULTS = join(REPO_ROOT, 'evals/results/sidekiq-agent.json');
const SUITE = 'sidekiq';
const ARMS = ['grep-baseline', 'ulsp'] as const;

describe('sidekiq answer contracts', () => {
  const suite = async () => (await loadSuites()).suites.find((s) => s.name === SUITE);
  it('asks for every newly failing test under each explicit mutation, including indirect callers', async () => {
    for (const [id, mutation] of [
      ['tests-delay-for', 'delay = 4'],
      ['tests-scheduled-enqueue', 'while false &&'],
      ['tests-fetch-retrieve', 'queue, job = nil'],
    ]) {
      const c = (await suite())?.cases.find((c) => c.id === id);
      if (!c) throw new Error(`missing ${id}`);
      expect(c.question).toContain(mutation);
      expect(c.question).toContain('all newly failing tests');
      expect(c.question).toContain('including indirect callers');
      expect(c.question).toContain('Exclude pre-existing baseline failures');
      expect(c.question).not.toContain('directly call');
    }
  });
  it('requires exactly one operator and a valid operand before grading', async () => {
    const { corpus } = await loadSuites();
    const s = await suite();
    const c = s?.cases[0];
    if (!s || !c) throw new Error('missing sidekiq');
    const errors = (check: unknown) =>
      validateSuite(
        JSON.parse(JSON.stringify({ ...s, cases: [{ ...c, exact: [check] }] })),
        corpus,
        () => true,
      );
    const operators = ['contains', 'notContains', 'matches', 'equals', 'setEquals', 'includes'];
    for (const first of operators) {
      for (const second of operators) {
        if (first === second) continue;
        expect(
          errors({ field: 'tests', [first]: first === 'setEquals' ? [] : 'x', [second]: 1 }).join(
            ' ',
          ),
        ).toContain('exactly one operator');
      }
      for (const operand of [null, 1, {}, ['x', 1]]) {
        expect(errors({ field: 'tests', [first]: operand }).length).toBeGreaterThan(0);
        expect(errors({ [first]: operand }).length).toBeGreaterThan(0);
      }
    }
    for (const check of [null, 1, [], {}, { field: 'tests' }])
      expect(errors(check).length).toBeGreaterThan(0);
    for (const check of [
      { contains: 'x' },
      { notContains: 'x' },
      { matches: 'x' },
      { field: 'tests', equals: 'x' },
      { field: 'tests', contains: 'x' },
      { field: 'tests', includes: 'x' },
      { field: 'tests', setEquals: [] },
      { field: 'tests', setEquals: ['x'] },
      { field: 'tests', setEquals: ['x', 'y z'], printed: ['A::b#test_0001_x', 'A#test_0012_y z'] },
    ])
      expect(errors(check)).toEqual([]);
    for (const check of [
      { field: 'tests', setEquals: ['x'], printed: ['A#test_0001_y'] },
      { field: 'tests', setEquals: ['x'], printed: ['A#x'] },
      { field: 'tests', setEquals: ['x'], printed: [] },
      { field: 'tests', setEquals: ['x'], printed: 'A#test_0001_x' },
      { field: 'tests', includes: 'x', printed: ['A#test_0001_x'] },
      { contains: 'x', printed: ['A#test_0001_x'] },
    ])
      expect(errors(check).join(' ')).toContain('printed needs each name of setEquals');
  });
  it('rejects malformed structured answers and validates structured checks at load time', async () => {
    const checks = [{ field: 'tests', includes: 'retrieves' }];
    for (const answer of [
      '',
      'null',
      '[]',
      '{}',
      '{"tests":"retrieves"}',
      '{"tests":["retrieves",1]}',
    ]) {
      expect(exactFailures(answer, checks).length).toBeGreaterThan(0);
    }
    expect(exactFailures('```json\n{"tests":["retrieves"]}\n```', checks)).toEqual([]);
    const s = await suite();
    if (!s) throw new Error('missing sidekiq');
    const { corpus } = await loadSuites();
    expect(
      validateSuite(
        {
          ...s,
          cases: [
            {
              ...s.cases[0],
              id: 'bad',
              question: 'q',
              rubric: 'r',
              exact: [{ field: '', equals: 'x' }],
            },
          ],
        },
        corpus,
        () => true,
      ).join(' '),
    ).toContain('field checks need');
  });
  it('requires all scheduled and fetch test names, never just a file', async () => {
    const truth = {
      'tests-scheduled-enqueue': [
        'executes client middleware',
        'should empty the retry and scheduled queues up to the current time',
        'can schedule',
      ],
      'tests-fetch-retrieve': ['retrieves', 'bulk requeues', 'deals with errors'],
    };
    for (const [id, tests] of Object.entries(truth)) {
      const c = (await suite())?.cases.find((c) => c.id === id);
      if (!c) throw new Error(`missing ${id}`);
      const files = [
        id === 'tests-scheduled-enqueue' ? 'test/scheduled_test.rb' : 'test/fetch_test.rb',
        'test/actors_test.rb',
      ];
      expect(exactFailures(JSON.stringify({ files, tests }), c.exact)).toEqual([]);
      for (const omitted of tests) {
        expect(
          exactFailures(
            JSON.stringify({ files, tests: tests.filter((t) => t !== omitted) }),
            c.exact,
          ).length,
        ).toBeGreaterThan(0);
      }
      expect(c.question).toContain('exact failing test name');
    }
  });
  it('requires separate complete test names, not a longer name containing the shorter', async () => {
    const c = (await suite())?.cases.find((c) => c.id === 'tests-delay-for');
    if (!c) throw new Error('missing delay task');
    const tests = [
      'retries with a default delay',
      'retries with a default delay and exception in case of configured with nil',
      'falls back to the default retry on exception',
    ];
    const answer = (tests: string[]) => JSON.stringify({ files: ['test/retry_test.rb'], tests });
    expect(exactFailures(answer(tests), c.exact)).toEqual([]);
    for (const omitted of tests) {
      expect(
        exactFailures(answer(tests.filter((t) => t !== omitted)), c.exact).length,
      ).toBeGreaterThan(0);
    }
  });
  it('requires a definition location, not an unrelated mention of the expected number', async () => {
    for (const [id, path, line] of [
      ['def-retry-delay', 'lib/sidekiq/job_retry.rb', 219],
      ['def-scheduled-enqueue', 'lib/sidekiq/scheduled.rb', 29],
      ['def-fetcher', 'lib/sidekiq/fetch.rb', 39],
    ] as const) {
      const c = (await suite())?.cases.find((c) => c.id === id);
      if (!c) throw new Error(`missing ${id}`);
      expect(exactFailures(`${path}:${line + 1} (not ${line})`, c.exact).length).toBeGreaterThan(0);
      expect(exactFailures(JSON.stringify({ location: `${path}:${line}` }), c.exact)).toEqual([]);
    }
  });
  it('rejects invented entries in exhaustive answers', async () => {
    for (const c of (await suite())?.cases ?? []) {
      const fields: Record<string, unknown> = {};
      for (const e of c.exact) {
        if (!('field' in e)) continue;
        if ('equals' in e) fields[e.field] = e.equals;
        if ('setEquals' in e) fields[e.field] = e.setEquals;
        if ('includes' in e) {
          const values = fields[e.field];
          fields[e.field] = [...(Array.isArray(values) ? values : []), e.includes];
        }
      }
      for (const field of ['files', 'tests', 'callers']) {
        const values = fields[field];
        if (!Array.isArray(values) || !values.length) continue;
        expect(exactFailures(JSON.stringify(fields), c.exact)).toEqual([]);
        expect(
          exactFailures(JSON.stringify({ ...fields, [field]: [...values].reverse() }), c.exact),
        ).toEqual([]);
        expect(
          exactFailures(
            JSON.stringify({ ...fields, [field]: [...values, 'invented test or fake.rb:1'] }),
            c.exact,
          ).join(' '),
        ).toContain('unexpected');
      }
    }
  });
  it('validates set and field-local evidence checks at the suite seam', async () => {
    const { corpus } = await loadSuites();
    const s = await suite();
    const c = s?.cases[0];
    if (!s || !c) throw new Error('missing sidekiq');
    for (const exact of [
      [{ field: 'callers', setEquals: 'not an array' }],
      [{ field: 'callers', setEquals: [1] }],
      [{ field: 'evidence', contains: 1 }],
    ]) {
      expect(
        validateSuite(
          JSON.parse(JSON.stringify({ ...s, cases: [{ ...c, exact }] })),
          corpus,
          () => true,
        ).join(' '),
      ).toContain('field checks need');
    }
    for (const value of [null, 'x', [1], {}]) {
      expect(
        exactFailures(JSON.stringify({ callers: value }), [{ field: 'callers', setEquals: [] }])
          .length,
      ).toBeGreaterThan(0);
    }
    expect(exactFailures('{"callers":[]}', [{ field: 'callers', setEquals: [] }])).toEqual([]);
  });
  it('requires nonexistent-method evidence in its own field and no callers', async () => {
    const c = (await suite())?.cases.find((c) => c.id === 'unused-mystery-method');
    if (!c) throw new Error('missing mystery task');
    const answer = {
      verdict: 'nonexistent',
      callers: [],
      evidence: 'Searched lib/sidekiq/processor.rb for mystery_helper: no definition or callers.',
    };
    expect(exactFailures(JSON.stringify(answer), c.exact)).toEqual([]);
    for (const bad of [
      { verdict: 'nonexistent', callers: ['lib/sidekiq/processor.rb:1'] },
      { ...answer, callers: ['fake.rb:1'] },
      { ...answer, evidence: '', other: 'lib/sidekiq/processor.rb mystery_helper' },
      { ...answer, evidence: ['lib/sidekiq/processor.rb'] },
    ])
      expect(exactFailures(JSON.stringify(bad), c.exact).length).toBeGreaterThan(0);
  });
  it('checks an affirmative verdict independently of caller evidence', async () => {
    const c = (await suite())?.cases.find((c) => c.id === 'unused-hard-shutdown');
    if (!c) throw new Error('missing shutdown task');
    const caller = 'lib/sidekiq/manager.rb:64';
    for (const answer of [
      `Not used. See ${caller}`,
      JSON.stringify({ verdict: 'not used', callers: [caller] }),
    ]) {
      expect(exactFailures(answer, c.exact).length).toBeGreaterThan(0);
    }
    expect(exactFailures(JSON.stringify({ verdict: 'used', callers: [caller] }), c.exact)).toEqual(
      [],
    );
  });
});

interface ResultRow {
  suite: string;
  case: string;
  arm: string;
  repo?: string;
  revision?: string;
  verdict?: string;
  right?: boolean;
  missed?: string[];
  diagnostics?: string[];
  exactFailures?: string[];
  toolCalls?: number;
  tokens?: number;
  record?: {
    answer?: string;
    toolCalls?: Record<string, number>;
    inputTokens?: number;
    outputTokens?: number;
    cacheReadTokens?: number;
    isError?: boolean;
  } | null;
}

interface Results {
  suite: string;
  repo?: string;
  revision?: string;
  status?: string;
  measured?: boolean;
  provenance?: { outcome?: string };
  rows: ResultRow[];
}

function checkMeasuredRow(r: ResultRow, c: EvalCase, repo: string, revision: string): void {
  const where = `${c.id}/${r.arm}`;
  expect(r.record?.isError, `${where}: a failed model call is not an answer`).not.toBe(true);
  const answer = r.record?.answer;
  if (!isNonblankAnswer(answer)) throw new Error(`${where}: no nonblank recorded answer`);
  const grading = gradeExact(answer, c.exact);
  expect(r.right, `${where}: exact verdict`).toBe(grading.exactFailures.length === 0);
  expect(r.missed, `${where}: missing truths`).toEqual(grading.missed);
  expect(r.diagnostics, `${where}: diagnostics`).toEqual(grading.diagnostics);
  expect(r.exactFailures, `${where}: combined failures`).toEqual(grading.exactFailures);
  expect(['right', 'wrong'], `${where}: verdict`).toContain(r.verdict);
  expect(r.verdict === 'right', `${where}: verdict contradicts right`).toBe(r.right);
  const { toolCalls, tokens } = resultTotals(r);
  expect(Number.isFinite(toolCalls), `${where}: toolCalls`).toBe(true);
  expect(toolCalls, `${where}: toolCalls`).toBeGreaterThan(0);
  expect(Number.isFinite(tokens), `${where}: tokens`).toBe(true);
  expect(tokens, `${where}: tokens`).toBeGreaterThan(0);
  expect(r.repo, `${where}: repo`).toBe(repo);
  expect(r.revision, `${where}: revision`).toBe(revision);
}

describe('measured-row validation', () => {
  it('rejects blank answers even with positive counts and a derived wrong verdict', async () => {
    const { suites } = await loadSuites();
    const c = suites.find((s) => s.name === SUITE)?.cases[0];
    if (!c) throw new Error('missing sidekiq');
    for (const answer of ['', ' \t\r\n']) {
      const r = {
        suite: SUITE,
        case: c.id,
        arm: 'ulsp',
        repo: 'repo',
        revision: 'pin',
        record: { answer, isError: false },
        toolCalls: 3,
        tokens: 100,
        ...gradeExact(answer, c.exact),
        right: false,
        verdict: 'wrong',
      };
      expect(() => checkMeasuredRow(r, c, 'repo', 'pin')).toThrow('nonblank recorded answer');
    }
  });

  it('misses four caller truths independently of malformed answers and invented extras', async () => {
    const { suites } = await loadSuites();
    const c = suites
      .find((s) => s.name === SUITE)
      ?.cases.find((c) => c.id === 'callers-retrieve-work');
    if (!c) throw new Error('missing callers task');
    const expected = [
      'lib/sidekiq/processor.rb:93',
      'test/fetch_test.rb:21',
      'test/fetch_test.rb:52',
      'test/fetch_test.rb:66',
    ];
    const missing = expected.map((location) => `callers missing ${JSON.stringify(location)}`);
    const parseError = 'answer must be a JSON object';
    const typeError = 'callers must be a string array';
    const unexpected = 'callers unexpected "invented.rb:1"';
    for (const [answer, diagnostics, failures] of [
      ...['', ' \t\r\n', 'not JSON', 'null', '[]'].map(
        (answer) => [answer, [parseError], [parseError]] as const,
      ),
      ...['{}', '{"callers":"wrong"}', '{"callers":["test/fetch_test.rb:21",1]}'].map(
        (answer) => [answer, [typeError], [typeError]] as const,
      ),
      ['{"callers":[]}', [], missing] as const,
      ['{"callers":["invented.rb:1"]}', [unexpected], [...missing, unexpected]] as const,
    ]) {
      const grading = gradeExact(answer, c.exact);
      expect(grading).toEqual({ missed: missing, diagnostics, exactFailures: failures });
      expect(exactFailures(answer, c.exact)).toEqual(failures);
      if (!isNonblankAnswer(answer)) continue;
      const row = {
        suite: SUITE,
        case: c.id,
        arm: 'ulsp',
        repo: 'repo',
        revision: 'pin',
        record: { answer, isError: false },
        toolCalls: 3,
        tokens: 100,
        ...grading,
        right: false,
        verdict: 'wrong',
      };
      checkMeasuredRow(row, c, 'repo', 'pin');
      if (diagnostics.length > 0) {
        expect(() =>
          checkMeasuredRow({ ...row, missed: grading.exactFailures }, c, 'repo', 'pin'),
        ).toThrow('missing truths');
      }
    }
    const partial = gradeExact(JSON.stringify({ callers: expected.slice(0, 1) }), c.exact);
    expect(partial.missed).toEqual(
      expected.slice(1).map((location) => `callers missing ${JSON.stringify(location)}`),
    );
    expect(partial.diagnostics).toEqual([]);
    expect(partial.exactFailures).toEqual(partial.missed);
    expect(gradeExact(JSON.stringify({ callers: expected }), c.exact)).toEqual({
      missed: [],
      diagnostics: [],
      exactFailures: [],
    });
    const extras = gradeExact(JSON.stringify({ callers: [...expected, 'invented.rb:1'] }), c.exact);
    expect(extras.missed).toEqual([]);
    expect(extras.diagnostics).toEqual(['callers unexpected "invented.rb:1"']);
    expect(extras.exactFailures).toEqual(extras.diagnostics);
  });

  it('separates forbidden text from missing truths without changing legacy failures', () => {
    expect(
      gradeExact('{"callers":[],"note":"invented"}', [
        { notContains: 'invented' },
        { field: 'callers', setEquals: ['site', 'site'] },
      ]),
    ).toEqual({
      missed: ['callers missing "site"'],
      diagnostics: ['contains "invented"'],
      exactFailures: ['contains "invented"', 'callers missing "site"'],
    });
  });
});

describe('the checked-in sidekiq agent run', () => {
  it('exists as a tracked result, not only a gitignored tmp/qa artifact', () => {
    expect(
      existsSync(RESULTS),
      `${RESULTS} is missing: run bin/qa evals + bin/qa judge and commit the result`,
    ).toBe(true);
  });

  it('has honest no-run provenance, or a measured run with verdicts derived from every answer', async () => {
    expect(existsSync(RESULTS)).toBe(true);
    const results = (await Bun.file(RESULTS).json()) as Results;
    const { suites, corpus, errors } = await loadSuites();
    expect(errors).toEqual([]);
    const suite = suites.find((s) => s.name === SUITE);
    expect(suite, `suite ${SUITE} is missing`).toBeDefined();
    if (!suite) return;
    const row = corpus.find((r) => r.name === SUITE);
    expect(row?.commit, 'sidekiq is not pinned in the corpus manifest').toBeDefined();
    const revision = row?.commit ?? '';

    expect(results.suite).toBe(SUITE);
    expect(results.repo).toBe(suite.repo);
    expect(results.revision).toBe(revision);
    expect(Array.isArray(results.rows)).toBe(true);
    if (results.measured !== true || results.status !== 'measured') {
      // A no-run file must say so plainly: no answers, verdicts, calls or tokens
      // to misread as a comparison, and no partial rows from one arm.
      expect(results.measured, `${RESULTS}: measured must be false without a run`).toBe(false);
      expect(results.status, `${RESULTS}: status must mark the missing run`).toBe(
        'no-run-recorded',
      );
      expect(results.rows, `${RESULTS}: a no-run file must hold no answers`).toEqual([]);
      expect(
        results.provenance?.outcome,
        `${RESULTS}: the no-run reason must be recorded`,
      ).toContain('Not logged in');
      return;
    }

    for (const c of suite.cases) {
      for (const arm of ARMS) {
        const found = results.rows.filter(
          (r) => r.suite === SUITE && r.case === c.id && r.arm === arm,
        );
        expect(found.length, `${c.id}/${arm}: expected exactly one row, got ${found.length}`).toBe(
          1,
        );
        const r = found[0] as ResultRow;
        checkMeasuredRow(r, c, suite.repo, revision);
      }
    }
    const expected = suite.cases.length * ARMS.length;
    expect(results.rows.length, `expected ${expected} rows, got ${results.rows.length}`).toBe(
      expected,
    );
  });
});
