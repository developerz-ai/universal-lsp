import { describe, expect, it } from 'bun:test';

import { QaError } from './lib/stats.ts';
import { COMMANDS, compareScip, type ScipFixture, validateScipBaseline } from './main.ts';

describe('bin/qa catalog', () => {
  it('every listed command is dispatched, and every dispatched command is listed', async () => {
    const src = await Bun.file(`${import.meta.dir}/main.ts`).text();
    const dispatched = [...src.matchAll(/^ {4}case '([a-z-]+)':$/gm)].map((m) => m[1]);
    const listed = COMMANDS.map(([cmd]) => cmd.split(' ')[0]);
    expect(dispatched.sort()).toEqual([...listed].sort());
  });

  it('feeds scripts/help.ts, so the catalog cannot drift from the dispatcher', async () => {
    const help = await Bun.file(`${import.meta.dir}/../help.ts`).text();
    expect(help).toContain("from './qa/main.ts'");
  });
});

describe('compareScip', () => {
  const fixture = (cases: ScipFixture['cases']): ScipFixture => ({
    corpus: 'fastapi',
    revision: 'bb8c2a64981d3e806575a445115f29eddf014c77',
    cases,
  });
  const symbol = (
    name: string,
    kind: 'definition' | 'reference' = 'definition',
  ): ScipFixture['cases'][number] => ({
    file: 'fastapi/applications.py',
    line: 48,
    name,
    kind,
    symbol: `fastapi/applications.py#${name}`,
    language: 'python',
  });

  it('scores a perfect candidate set without false positives', () => {
    const r = compareScip(fixture([symbol('FastAPI')]), [['fastapi/applications.py#FastAPI']]);
    expect(r).toEqual({
      corpus: 'fastapi',
      revision: 'bb8c2a64981d3e806575a445115f29eddf014c77',
      precision: 1,
      recall: 1,
      truePositives: 1,
      falsePositives: 0,
      falseNegatives: 0,
      total: 1,
    });
  });

  it('counts every extra candidate as a false positive', () => {
    const r = compareScip(fixture([symbol('FastAPI', 'reference')]), [
      ['fastapi/applications.py#FastAPI', 'fastapi/params.py#FastAPI'],
    ]);
    expect(r.precision).toBeCloseTo(0.5);
    expect(r.recall).toBe(1);
    expect(r.falsePositives).toBe(1);
  });

  it('counts a missing candidate as a false negative', () => {
    const r = compareScip(fixture([symbol('FastAPI')]), [['other.py#FastAPI']]);
    expect(r.precision).toBe(0);
    expect(r.recall).toBe(0);
    expect(r.falsePositives).toBe(1);
    expect(r.falseNegatives).toBe(1);
  });

  it('refuses a candidate count that does not match the fixture', () => {
    expect(() => compareScip(fixture([symbol('FastAPI')]), [])).toThrow(QaError);
    expect(() =>
      compareScip(fixture([symbol('FastAPI')]), [['fastapi/applications.py#FastAPI'], []]),
    ).toThrow(/candidate sets/);
  });
});

describe('SCIP baseline validation', () => {
  it('rejects missing, nonnumeric, out-of-range and mismatched baseline values', () => {
    const result = { corpus: 'example', revision: 'abc' };
    for (const baseline of [
      { ...result },
      { ...result, revision: 'other', precision: 1, recall: 1 },
      { ...result, precision: '1', recall: 1 },
      { ...result, precision: -0.1, recall: 1 },
      { ...result, precision: 1, recall: 1.1 },
      { ...result, precision: Number.NaN, recall: 1 },
    ]) {
      expect(() => validateScipBaseline(baseline, result, 'baseline.json')).toThrow(QaError);
    }
    expect(() =>
      validateScipBaseline({ ...result, precision: 0, recall: 1 }, result, 'baseline.json'),
    ).not.toThrow();
  });
});
