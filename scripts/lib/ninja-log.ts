/**
 * Read a `.ninja_log` — one line per finished build edge:
 * `start_ms <TAB> end_ms <TAB> mtime <TAB> output <TAB> command_hash`.
 * Ninja appends on every build, so an output rebuilt five times has five lines;
 * the last one is the build that produced what is on disk.
 *
 * The log does not mark where one `ninja` invocation ends: timestamps restart
 * per invocation and ninja rewrites the file in hash order when it compacts it.
 * So this is the cost of the tree as built, never "the last build".
 */
export interface BuildEdge {
  output: string;
  ms: number;
}

export class NinjaLogError extends Error {}

export function parseNinjaLog(text: string): BuildEdge[] {
  const [header, ...rows] = text.split('\n');
  if (!header?.startsWith('# ninja log v')) {
    throw new NinjaLogError(
      `not a ninja log: the first line is ${JSON.stringify(header ?? '')}, expected "# ninja log v<N>"`,
    );
  }
  const latest = new Map<string, number>();
  for (const row of rows) {
    if (!row || row.startsWith('#')) continue;
    const [start, end, , output] = row.split('\t');
    const ms = Number(end) - Number(start);
    if (!output || Number.isNaN(ms)) {
      throw new NinjaLogError(`unreadable ninja log row: ${JSON.stringify(row)}`);
    }
    latest.set(output, ms);
  }
  return [...latest].map(([output, ms]) => ({ output, ms }));
}

/** The `n` slowest compiles — objects and precompiled headers; links are left out. */
export function slowestCompiles(edges: BuildEdge[], n: number): BuildEdge[] {
  return edges
    .filter((e) => /\.(o|obj|gch|pch)$/.test(e.output))
    .sort((a, b) => b.ms - a.ms)
    .slice(0, n);
}
