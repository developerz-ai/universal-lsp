/**
 * Summarise clang `-ftime-trace` output: one JSON per translation unit, written
 * beside its object. A "Source" event is one header's parse, nested includes
 * included — summed over every unit that pulled it in, that is the header's
 * price to the whole build. A header inside a precompiled header is parsed once,
 * by the compile that builds the PCH, and that compile writes a trace too.
 *
 * Clang writes "Source" either as one complete event (`ph: "X"`, with `dur`) or,
 * in newer releases, as a begin/end pair (`"b"` carries the path, the next
 * unmatched `"e"` closes it). Both are read.
 */
import { mkdirSync, rmSync } from 'node:fs';
import { Glob } from 'bun';

import { runOrThrow } from './cmd.ts';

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
  /** How many traces were read: one per compile, a PCH's included. */
  units: number;
  frontendMs: number;
  backendMs: number;
  headers: HeaderCost[];
}

export interface TraceFile {
  path: string;
  events: TraceEvent[];
}

export class TraceError extends Error {}

/**
 * Configure the `trace` preset of the project at `root`, from inside its build tree, whose path is
 * returned. With CMake 4.5 clang leaves a trace called `-.json` where cmake was started: at the
 * root it could only be removed by its name, and a file of that name there may be somebody's.
 */
export async function configureTraced(root: string, fds: number[] = []): Promise<string> {
  const dir = `${root}/build/trace`;
  mkdirSync(dir, { recursive: true });
  await runOrThrow(['cmake', '-S', root, '--preset', 'trace'], dir, fds);
  return dir;
}

/** How every clang trace begins. Enough to know one without parsing it. */
const TRACE_HEAD = '{"traceEvents"';

/**
 * The path of every trace under the build tree `dir`. Clang names a trace after
 * its object, and a PCH's object is not a `.cpp`: so this takes every JSON in a
 * target's object directory (`CMakeFiles/<target>.dir/`, where only the
 * compiler writes) and keeps the ones that begin as a trace does.
 */
async function* tracePaths(dir: string): AsyncGenerator<string> {
  for await (const rel of new Glob('**/CMakeFiles/*.dir/**/*.json').scan({ cwd: dir })) {
    const path = `${dir}/${rel}`;
    const head = await Bun.file(path).slice(0, TRACE_HEAD.length).text();
    if (head === TRACE_HEAD) yield path;
  }
}

/** Every trace under the build tree `dir`, parsed one at a time. */
export async function* traceFiles(dir: string): AsyncGenerator<TraceFile> {
  for await (const path of tracePaths(dir)) {
    let json: { traceEvents: TraceEvent[] };
    try {
      json = await Bun.file(path).json();
    } catch (err) {
      throw new TraceError(
        `${path} is not valid JSON (${(err as Error).message}) — a compile was interrupted ` +
          'while writing it. Rerun bin/dev build-times --trace: it clears old traces first.',
      );
    }
    yield { path, events: json.traceEvents };
  }
}

/**
 * Delete every trace under `dir`. The build system does not know these files —
 * they are a side effect of a compiler flag — so no clean removes the trace of
 * a source that has since left its target, and the next report would count it.
 * Nothing is parsed: the trace a killed compile left half-written goes too.
 */
export async function clearTraces(dir: string): Promise<void> {
  for await (const path of tracePaths(dir)) rmSync(path);
}

/** Folds the traces in one at a time: a whole build's events never sit in memory together. */
export async function summariseTraces(
  traces: Iterable<TraceEvent[]> | AsyncIterable<TraceEvent[]>,
  top: number,
): Promise<TraceSummary> {
  let units = 0;
  let frontend = 0;
  let backend = 0;
  const headers = new Map<string, HeaderCost>();

  for await (const events of traces) {
    units += 1;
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
    units,
    frontendMs: frontend / 1000,
    backendMs: backend / 1000,
    headers: [...headers.values()].sort((a, b) => b.ms - a.ms).slice(0, top),
  };
}
