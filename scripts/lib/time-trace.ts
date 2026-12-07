/**
 * Summarise clang `-ftime-trace` output: one JSON per translation unit, written
 * beside its object. A "Source" event is one header's parse, nested includes
 * included — summed over every unit that pulled it in, that is the header's
 * price to the whole build. A header inside a precompiled header is not parsed
 * and so does not appear.
 *
 * Clang writes "Source" either as one complete event (`ph: "X"`, with `dur`) or,
 * in newer releases, as a begin/end pair (`"b"` carries the path, the next
 * unmatched `"e"` closes it). Both are read.
 */
export interface TraceEvent {
  name: string;
  ph?: string;
  /** Microseconds since the compiler started. */
  ts?: number;
  /** Microseconds. */
  dur?: number;
  args?: { detail?: string };
}

export interface HeaderCost {
  header: string;
  ms: number;
  /** How many translation units included it. */
  units: number;
}

export interface TraceSummary {
  frontendMs: number;
  backendMs: number;
  headers: HeaderCost[];
}

export function summariseTraces(units: TraceEvent[][], top: number): TraceSummary {
  let frontend = 0;
  let backend = 0;
  const headers = new Map<string, HeaderCost>();

  for (const events of units) {
    const seen = new Set<string>();
    const open: Array<{ header: string; ts: number }> = [];
    const charge = (header: string, us: number) => {
      const cost = headers.get(header) ?? { header, ms: 0, units: 0 };
      cost.ms += us / 1000;
      if (!seen.has(header)) cost.units += 1;
      seen.add(header);
      headers.set(header, cost);
    };

    for (const e of events) {
      if (e.name === 'Total Frontend') frontend += e.dur ?? 0;
      else if (e.name === 'Total Backend') backend += e.dur ?? 0;
      else if (e.name !== 'Source') continue;
      else if (e.ph === 'b' && e.args?.detail) open.push({ header: e.args.detail, ts: e.ts ?? 0 });
      else if (e.ph === 'e') {
        const begun = open.pop();
        if (begun) charge(begun.header, (e.ts ?? 0) - begun.ts);
      } else if (e.args?.detail) charge(e.args.detail, e.dur ?? 0);
    }
  }

  return {
    frontendMs: frontend / 1000,
    backendMs: backend / 1000,
    headers: [...headers.values()].sort((a, b) => b.ms - a.ms).slice(0, top),
  };
}
