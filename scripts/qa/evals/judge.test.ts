import { describe, expect, it } from 'bun:test';

import { judgePrompt, maxScore, parseVerdict, summarize } from './judge.ts';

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

  it('averages each arm over the cases it answered, normalized to 0..1', () => {
    expect(
      summarize([
        { arm: 'ulsp', score: 3, max: 3 },
        { arm: 'ulsp', score: 2, max: 4 },
        { arm: 'grep-baseline', score: 0, max: 3 },
      ]),
    ).toEqual([
      { arm: 'grep-baseline', cases: 1, mean: 0 },
      { arm: 'ulsp', cases: 2, mean: 0.75 },
    ]);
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
