import { describe, expect, it } from 'bun:test';

import type { EdgeScores } from './scip-edges.ts';
import { type Baseline, baselineEntry, gate, improvements } from './scip-score.ts';

/** The gate's own fixtures: a whole-describe move out of scip.test.ts (SRP). */
const whole = { omitted: [], extra: [] };
const edges = (raw: number, adjusted = raw): EdgeScores => {
  const of = (precision: number) => ({ judged: 1000, right: precision * 1000, precision });
  return {
    certain: {
      raw: of(raw),
      adjusted: of(adjusted),
      adjustments: {
        constructor: 0,
        module_function: 0,
        inherited_ivar: 0,
        local_member: 0,
        own_class: 0,
        using: 0,
        impl: 0,
      },
      unseen: 0,
      silent: 0,
      noAnswer: 0,
      unjudged: 0,
    },
    candidate: of(0.1),
  };
};
const certain = { raw: 0.9, adjusted: 0.9 };
const at = (r: number, p: number, sampled = 5) => ({
  byKind: {},
  definitionsByKind: {},
  definitions: { truth: 1, answered: 1, matched: 1, recall: r, precision: p },
  references: { truth: sampled, answered: 1, matched: 1, recall: r, precision: p },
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
      certain: { raw, adjusted },
    });
    const run = (now: [number, number], was: [number, number]) =>
      gate(at(0.8, 0.9), edges(...now), whole, row(...was));
    expect(run([0.88, 0.893], [0.88, 0.893])).toEqual([]); // under the target, not yet met
    expect(run([0.86, 0.893], [0.88, 0.893])).toEqual([expect.stringContaining('certain.raw')]);
    // Half a point of drift is inside the tolerance, but not below a target already met.
    expect(run([0.94, 0.949], [0.94, 0.953])).toEqual([expect.stringContaining('0.95 target')]);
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
