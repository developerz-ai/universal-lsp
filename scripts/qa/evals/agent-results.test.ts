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
import { exactFailures } from './suite.ts';

const RESULTS = join(REPO_ROOT, 'evals/results/sidekiq-agent.json');
const SUITE = 'sidekiq';
const ARMS = ['grep-baseline', 'ulsp'] as const;

interface ResultRow {
  suite: string;
  case: string;
  arm: string;
  repo?: string;
  revision?: string;
  verdict?: string;
  right?: boolean;
  missed?: string[];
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
        const where = `${c.id}/${arm}`;
        expect(r.record?.isError, `${where}: a failed model call is not an answer`).not.toBe(true);
        expect(typeof r.record?.answer, `${where}: no recorded answer`).toBe('string');
        const answer = r.record?.answer ?? '';
        const failures = exactFailures(answer, c.exact);
        expect(
          r.right,
          `${where}: verdict disagrees with its exact checks: ${failures.join(', ')}`,
        ).toBe(failures.length === 0);
        expect(r.missed, `${where}: missed must list the failed exact checks`).toEqual(failures);
        expect(['right', 'wrong'], `${where}: verdict`).toContain(r.verdict);
        expect((r.verdict === 'right') === r.right, `${where}: verdict contradicts right`).toBe(
          true,
        );
        expect(Array.isArray(r.missed), `${where}: missed`).toBe(true);
        const toolCalls =
          r.toolCalls ??
          Object.values(r.record?.toolCalls ?? {}).reduce((a: number, b) => a + (b as number), 0);
        const tokens =
          r.tokens ??
          (r.record?.inputTokens ?? 0) +
            (r.record?.outputTokens ?? 0) +
            (r.record?.cacheReadTokens ?? 0);
        expect(Number.isFinite(toolCalls), `${where}: toolCalls`).toBe(true);
        expect(toolCalls, `${where}: toolCalls must show that the arm did work`).toBeGreaterThan(0);
        expect(Number.isFinite(tokens), `${where}: tokens`).toBe(true);
        expect(tokens, `${where}: tokens`).toBeGreaterThan(0);
        expect(r.repo, `${where}: repo`).toBe(suite.repo);
        expect(r.revision, `${where}: revision`).toBe(revision);
      }
    }
    const expected = suite.cases.length * ARMS.length;
    expect(results.rows.length, `expected ${expected} rows, got ${results.rows.length}`).toBe(
      expected,
    );
  });
});
