import { describe, expect, it } from 'bun:test';

import { judgeArgv, judgeMain, judgePrompt, maxScore, parseVerdict, summarize } from './judge.ts';

const rubric =
  '# Rubric: navigation\n\nScore 0–3. The judge sees the question.\n\n- **3** — all.\n';

describe('the LLM judge', () => {
  it('reads the top score from the rubric, and refuses a rubric without one', () => {
    expect(maxScore(rubric)).toBe(3);
    expect(() => maxScore('# no scale here')).toThrow(/Score 0–N/);
  });

  it('shows the question, rubric and answer, never the arm', () => {
    const p = judgePrompt('Where is main?', rubric, 'src/main.rs');
    expect(p).toContain('Where is main?');
    expect(p).toContain('Score 0–3');
    expect(p).toContain('src/main.rs');
    expect(p).not.toMatch(/ulsp|codegraph|grep-baseline/);
  });

  it('parses the one-line JSON verdict, and rejects anything off the scale', () => {
    expect(parseVerdict('{"score": 2, "why": "half the items"}', 3)).toEqual({
      score: 2,
      why: 'half the items',
    });
    expect(parseVerdict('Sure!\n```json\n{"score":3,"why":"all"}\n```', 3).score).toBe(3);
    expect(() => parseVerdict('{"score": 4, "why": "x"}', 3)).toThrow(/0\.\.3/);
    expect(() => parseVerdict('no json', 3)).toThrow(/no JSON verdict/);
  });

  it('averages each arm over every case, normalized to 0..1', () => {
    expect(
      summarize(
        [
          { arm: 'ulsp', case: 'a', score: 3, max: 3 },
          { arm: 'ulsp', case: 'b', score: 2, max: 4 },
          { arm: 'grep-baseline', case: 'a', score: 0, max: 3 },
          { arm: 'grep-baseline', case: 'b', score: 3, max: 3 },
        ],
        ['a', 'b'],
      ),
    ).toEqual([
      { arm: 'grep-baseline', cases: 2, mean: 0.5, complete: true },
      { arm: 'ulsp', cases: 2, mean: 0.75, complete: true },
    ]);
  });

  it('a failed answer scores zero: one perfect case cannot beat twelve good ones', () => {
    const rows = [
      { arm: 'lucky', case: 'c0', score: 3, max: 3 },
      ...Array.from({ length: 11 }, (_, i) => ({
        arm: 'lucky',
        case: `c${i + 1}`,
        score: 0,
        max: 1,
      })),
      ...Array.from({ length: 12 }, (_, i) => ({
        arm: 'steady',
        case: `c${i}`,
        score: 9,
        max: 10,
      })),
    ];
    const cases = Array.from({ length: 12 }, (_, i) => `c${i}`);
    const [lucky, steady] = summarize(rows, cases);
    expect(lucky?.mean).toBeCloseTo(1 / 12);
    expect(steady?.mean).toBeCloseTo(0.9);
  });

  it('an arm missing a case is incomplete, so no parity is claimed for it', () => {
    const out = summarize(
      [
        { arm: 'ulsp', case: 'a', score: 1, max: 1 },
        { arm: 'ulsp', case: 'b', score: 0, max: 1 },
        { arm: 'codegraph', case: 'a', score: 1, max: 1 },
      ],
      ['a', 'b'],
    );
    expect(out.find((s) => s.arm === 'codegraph')).toEqual({
      arm: 'codegraph',
      cases: 1,
      mean: 1,
      complete: false,
    });
  });

  it('runs the judge with no built-in tools and no MCP servers', () => {
    const argv = judgeArgv('prompt', '/tmp/empty-mcp.json');
    expect(argv.slice(argv.indexOf('--tools'), argv.indexOf('--tools') + 2)).toEqual([
      '--tools',
      '',
    ]);
    expect(argv).toContain('--strict-mcp-config');
    expect(argv.slice(argv.indexOf('--mcp-config'), argv.indexOf('--mcp-config') + 2)).toEqual([
      '--mcp-config',
      '/tmp/empty-mcp.json',
    ]);
    expect(argv).not.toContain('--allowedTools');
  });

  it('without the claude CLI an explicit input is a setup error, never a silent pass', async () => {
    await expect(judgeMain(['/nonexistent/evals.json'], async () => false)).rejects.toThrow(
      /claude/,
    );
  });
});

describe('the checked-in rubrics', () => {
  it('each states the scale the judge reads', async () => {
    const dir = `${import.meta.dir}/../../../evals/rubrics`;
    const files = [...new Bun.Glob('*.md').scanSync(dir)];
    expect(files.length).toBeGreaterThan(0);
    for (const f of files)
      expect(maxScore(await Bun.file(`${dir}/${f}`).text())).toBeGreaterThan(0);
  });
});
