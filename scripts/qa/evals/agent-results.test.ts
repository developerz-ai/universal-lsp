/**
 * A committed model-in-the-loop run is evidence only when both arms answered
 * every case of the suite. A gitignored `tmp/qa/<date>` report is not a result:
 * this pins evals/results/sidekiq-agent.json to the suite it claims to grade.
 */
import { describe, expect, it } from 'bun:test';
import { existsSync } from 'node:fs';
import { join } from 'node:path';

import { REPO_ROOT } from '../../lib/git.ts';
import { loadSuites } from './run.ts';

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
    toolCalls?: Record<string, number>;
    inputTokens?: number;
    outputTokens?: number;
    cacheReadTokens?: number;
  } | null;
}

interface Results {
  suite: string;
  repo?: string;
  revision?: string;
  rows: ResultRow[];
}

describe('the checked-in sidekiq agent run', () => {
  it('exists as a tracked result, not only a gitignored tmp/qa artifact', () => {
    expect(
      existsSync(RESULTS),
      `${RESULTS} is missing: run bin/qa evals + bin/qa judge and commit the result`,
    ).toBe(true);
  });

  it('covers every case in both arms with recorded metrics at the pinned revision', async () => {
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
        expect(['right', 'wrong'], `${where}: verdict`).toContain(r.verdict);
        expect(typeof r.right, `${where}: right`).toBe('boolean');
        expect((r.verdict === 'right') === r.right, `${where}: verdict contradicts right`).toBe(
          true,
        );
        expect(Array.isArray(r.missed), `${where}: missed`).toBe(true);
        expect(
          (r.missed ?? []).every((m) => typeof m === 'string'),
          `${where}: missed entries`,
        ).toBe(true);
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
