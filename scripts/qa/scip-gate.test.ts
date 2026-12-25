import { describe, expect, it } from 'bun:test';

import type { EdgeScores } from './scip-edges.ts';
import { type Baseline, baselineEntry, gate, improvements } from './scip-score.ts';

/** The gate's own fixtures: a whole-describe move out of scip.test.ts (SRP). */
const whole = { omitted: [], extra: [] };
/** Of 1000 certain edges; `said`, C++ alone: how many SCIP has an opinion on, and confirms. */
const edges = (raw: number, adjusted = raw, said?: [number, number]): EdgeScores => {
  const of = (precision: number) => ({ judged: 1000, right: precision * 1000, precision });
  return {
    certain: {
      raw: of(raw),
      adjusted: of(adjusted),
      outsideMacros: of(raw),
      opinion: said ? { judged: said[0], right: said[1], precision: said[1] / said[0] } : null,
      adjustments: {
        constructor: 0,
        module_function: 0,
        inherited_ivar: 0,
        local_member: 0,
        own_attribute: 0,
        own_class: 0,
        using: 0,
        impl: 0,
      },
      unseen: 0,
      macroBody: 0,
      macroConfirmed: 0,
      silent: 0,
      noAnswer: 0,
      unjudged: 0,
    },
    candidate: of(0.1),
    alone: of(0.1),
  };
};
const certain = { raw: 0.9, adjusted: 0.9, confirmed: 900 };
const at = (r: number, p: number, sampled = 5) => ({
  byKind: {},
  definitionsByKind: {},
  definitions: { truth: 1, answered: 1, matched: 1, recall: r, precision: p },
  references: { truth: sampled, answered: 1, matched: 1, recall: r, precision: p },
  byPlace: 0,
  atName: null,
});

describe('gate', () => {
  it('passes within one point of the baseline and fails past it, naming the metric', () => {
    const base = { recall: 0.8, precision: 0.9 };
    const baseline = { definitions: base, references: base, certain };
    expect(gate(at(0.795, 0.895), edges(0.9), whole, { refs: 5, ...baseline })).toEqual([]);
    const bad = gate(at(0.78, 0.9), edges(0.9), whole, { refs: 5, ...baseline });
    expect(bad).toHaveLength(2);
    expect(bad[0]).toContain('definitions.recall');
  });

  it('fails a repo with no baseline, whatever it scored', () => {
    expect(gate(at(1, 1), edges(0.9), whole, null)).toEqual([
      expect.stringContaining('no baseline'),
    ]);
  });

  it('fails when the truth set is not the one the baseline was measured on', () => {
    const base = { recall: 0.8, precision: 0.9 };
    const baseline = { refs: 5, definitions: base, references: base, certain };
    const short = gate(at(0.8, 0.9), edges(0.9), { omitted: ['a.go'], extra: [] }, baseline);
    expect(short).toEqual([expect.stringContaining('omitted documents changed')]);
    expect(short[0]).toContain('+a.go');
    const known = { ...baseline, coverage: { omitted: ['a.go'], extra: ['gen.go'] } };
    expect(gate(at(0.8, 0.9), edges(0.9), { omitted: ['a.go'], extra: ['gen.go'] }, known)).toEqual(
      [],
    );
    expect(gate(at(0.8, 0.9), edges(0.9), whole, known)).toHaveLength(2);
  });

  it('names a baseline left behind by an improvement, without failing', () => {
    const base = { recall: 0.2, precision: 0.9 };
    const baseline = { refs: 5, definitions: base, references: base, certain };
    expect(gate(at(0.8, 0.9), edges(0.9), whole, baseline)).toEqual([]);
    expect(improvements(at(0.8, 0.9), edges(0.9), baseline)).toHaveLength(2);
    expect(improvements(at(0.205, 0.9), edges(0.9), baseline)).toEqual([]);
  });

  it('gates certain-edge precision, raw and adjusted, and holds a target once met', () => {
    const base = { recall: 0.8, precision: 0.9 };
    const row = (raw: number, adjusted: number): Baseline => ({
      refs: 5,
      definitions: base,
      references: base,
      certain: { raw, adjusted, confirmed: raw * 1000 },
    });
    const run = (now: [number, number], was: [number, number]) =>
      gate(at(0.8, 0.9), edges(...now), whole, row(...was));
    expect(run([0.88, 0.893], [0.88, 0.893])).toEqual([]); // under the target, not yet met
    expect(run([0.86, 0.893], [0.88, 0.893])).toEqual([
      expect.stringContaining('certain.raw'),
      expect.stringContaining('certain.confirmed'),
    ]);
    // Half a point of drift is inside the tolerance, but not below a target already met.
    expect(run([0.94, 0.949], [0.94, 0.953])).toEqual([expect.stringContaining('0.95 target')]);
  });

  // javapoet, 2026-12-24: 33 of 1726 confirmed edges had become guesses, and precision was
  // where it had been, 0.984: what is no longer called certain is no longer judged.
  it('pins how many certain edges SCIP confirms, which precision does not see fall', () => {
    const base = { recall: 0.8, precision: 0.9 };
    const row = { refs: 5, definitions: base, references: base };
    const run = (right: number, judged: number, confirmed?: number) => {
      const now = edges(0.984);
      now.certain.raw = { judged, right, precision: right / judged };
      const pins = {
        raw: 0.984,
        adjusted: 0.984,
        ...(confirmed === undefined ? {} : { confirmed }),
      };
      return [
        gate(at(0.8, 0.9), now, whole, { ...row, certain: pins }),
        improvements(at(0.8, 0.9), now, { ...row, certain: pins }),
      ];
    };
    expect(run(1726, 1754, 1726)).toEqual([[], []]);
    expect(run(1709, 1737, 1726)).toEqual([[], []]); // within one per cent
    expect(run(1708, 1736, 1726)).toEqual([
      [expect.stringContaining('certain.confirmed 1708 is below the baseline 1726')],
      [],
    ]);
    expect(run(1744, 1772, 1726)).toEqual([[], [expect.stringContaining('raise it')]]);
    expect(run(1726, 1754)).toEqual([
      [expect.stringContaining('certain.confirmed has no baseline: record 1726')],
      [],
    ]);
  });

  describe('C++, of whose certain edges SCIP leaves many without an opinion', () => {
    const base = { recall: 0.8, precision: 0.9 };
    const row = { refs: 5, definitions: base, references: base };
    const cxx = { ...row, certain: { raw: 0.9, adjusted: 0.955, confirmed: 900, noOpinion: 0.08 } };
    const run = (said: [number, number], adjusted = 0.955) =>
      gate(at(0.8, 0.9), edges(0.9, adjusted, said), whole, cxx);

    it('is held to 0.99 of those it has one on, not to 0.95 of all', () => {
      expect(run([1000, 990])).toEqual([]);
      expect(run([1000, 990], 0.947)).toEqual([]); // under 0.95, within a point of its pin
      expect(run([1000, 990], 0.94)).toEqual([expect.stringContaining('certain.adjusted')]);
      expect(run([1000, 989])).toEqual([expect.stringContaining('under the 0.99 floor')]);
    });

    it('may not grow the share without one by more than a point', () => {
      expect(run([911, 911])).toEqual([]);
      // Edges wrong where SCIP is silent contradict nothing: more silence is all there is.
      expect(run([900, 900])).toEqual([expect.stringContaining('certain.noOpinion 0.100')]);
      const unpinned = { ...row, certain };
      expect(gate(at(0.8, 0.9), edges(0.9, 0.9, [920, 920]), whole, unpinned)).toEqual([
        expect.stringContaining('certain.noOpinion has no baseline: record 0.08'),
      ]);
    });

    it('is held at the name itself too, where the uses of macros cannot outvote a miss', () => {
      const named = (recall: number, precision: number) => ({
        ...at(0.8, 0.9),
        atName: { truth: 5, answered: 5, matched: 4, recall, precision },
      });
      const all = edges(0.9, 0.955, [1000, 990]);
      const pinned = { ...cxx, atName: { recall: 0.81, precision: 0.82 } };
      expect(gate(named(0.805, 0.815), all, whole, pinned)).toEqual([]);
      expect(gate(named(0.79, 0.8), all, whole, pinned)).toEqual([
        expect.stringContaining('atName.recall'),
        expect.stringContaining('atName.precision'),
      ]);
      expect(gate(named(0.9, 0.9), all, whole, cxx)).toEqual([
        expect.stringContaining('atName has no baseline'),
      ]);
      expect(baselineEntry(named(0.8142, 0.8164), all, whole).atName).toEqual({
        recall: 0.814,
        precision: 0.816,
      });
    });

    it('leaves every other row under 0.95, whatever its baseline says', () => {
      const failed = gate(at(0.8, 0.9), edges(0.9, 0.949), whole, cxx);
      expect(failed).toEqual([expect.stringContaining('0.95 target')]);
    });

    it('records that share', () => {
      const entry = baselineEntry(at(0.8, 0.9), edges(0.9, 0.9, [918, 918]), whole);
      expect(entry.certain).toEqual({ ...certain, noOpinion: 0.082 });
    });
  });

  it('prints the entry to record, rounded down, with the coverage only when it is partial', () => {
    expect(baselineEntry(at(0.8159, 0.9), edges(0.9), whole)).toEqual({
      refs: 5,
      definitions: { recall: 0.815, precision: 0.9 },
      references: { recall: 0.815, precision: 0.9 },
      certain,
    });
    const coverage = { omitted: ['a.go'], extra: [] };
    expect(baselineEntry(at(1, 1), edges(0.9), coverage).coverage).toEqual(coverage);
  });

  // A smaller sample is a different measurement: one right answer out of one
  // must not stand in for the 2,000-reference baseline. The size compared is
  // the sample actually scored, not the --refs asked for: an index with 1,999
  // references asked for 2,000 still yields 1,999.
  it("refuses to compare a sample size other than the baseline's, counting what was scored", () => {
    const base = { recall: 0.8, precision: 0.9 };
    const baseline = { refs: 2000, definitions: base, references: base, certain };
    expect(gate(at(1, 1, 2000), edges(0.9), whole, baseline)).toEqual([]);
    const refused = gate(at(1, 1, 1), edges(0.9), whole, baseline);
    expect(refused).toHaveLength(1);
    expect(refused[0]).toContain('--refs 2000');
    const short = gate(at(1, 1, 1999), edges(0.9), whole, baseline);
    expect(short).toHaveLength(1);
    expect(short[0]).toContain('scored 1999');
  });
});
