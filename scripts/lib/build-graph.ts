/**
 * What a configured build tree would make and from what, read from its build.ninja: which
 * objects a test binary needs is what says how much two shards would compile twice
 * (suite-shards.ts). Read only; nothing is built or regenerated.
 */

export class BuildGraphError extends Error {}

interface Edge {
  /** Names a set of others and makes nothing itself. */
  phony: boolean;
  inputs: string[];
}

export type BuildGraph = Map<string, Edge>;

/** `build <outputs>[ | <more outputs>]: <rule> <inputs>[ | <implicit>][ || <order-only>]` */
const EDGE = /^build ((?:[^:$\n]|\$.)+): (\S+)(.*)$/gm;

/**
 * The paths of a list, ninja's escapes undone (`D$:/a`, `my$ dir`), and with the one kind of
 * slash: CMake writes the other on Windows, where ninja takes both.
 */
const paths = (list: string) =>
  list
    .split(/(?<!\$) +/)
    .filter((word) => word !== '' && !/^\|[|@]?$/.test(word))
    .map((word) => word.replace(/\$([ :$])/g, '$1').replaceAll('\\', '/'));

export function buildGraph(ninja: string): BuildGraph {
  const graph: BuildGraph = new Map();
  for (const [, outputs = '', rule, inputs = ''] of ninja
    .replace(/\$\r?\n\s*/g, '')
    .matchAll(EDGE)) {
    const edge = { phony: rule === 'phony', inputs: paths(inputs.trimEnd()) };
    for (const output of paths(outputs)) graph.set(output, edge);
  }
  if (!graph.has('all')) {
    throw new BuildGraphError(
      'build.ninja names no `all`: not a build tree CMake configured. Fix: cmake --preset <tree>',
    );
  }
  return graph;
}

/** What `cmake --build` makes when it is asked for nothing by name. */
export function defaultOutputs(graph: BuildGraph): string[] {
  const made = new Set<string>();
  const seen = new Set<string>();
  const open = ['all'];
  for (let name = open.pop(); name !== undefined; name = open.pop()) {
    if (seen.has(name)) continue;
    seen.add(name);
    const edge = graph.get(name);
    if (edge?.phony) open.push(...edge.inputs);
    else if (edge) made.add(name);
  }
  return [...made].sort();
}

const isObject = (path: string) => /\.(?:cpp|cc)\.(?:o|obj)$/.test(path);

/**
 * The sources of `output` itself, as build.ninja names them: not a library's it links, nor those
 * of the target whose precompiled header it takes.
 */
export const ownSources = (graph: BuildGraph, output: string): string[] =>
  (graph.get(output)?.inputs ?? [])
    .filter(isObject)
    .flatMap((object) => graph.get(object)?.inputs.slice(0, 1) ?? []);

/** The compiled C++ objects `output` needs. A C object is a grammar's or a pinned library's: cached. */
export function objectsOf(graph: BuildGraph, output: string): Set<string> {
  const objects = new Set<string>();
  const seen = new Set<string>();
  const open = [output];
  for (let name = open.pop(); name !== undefined; name = open.pop()) {
    if (seen.has(name)) continue;
    seen.add(name);
    if (isObject(name)) objects.add(name);
    open.push(...(graph.get(name)?.inputs ?? []));
  }
  return objects;
}

/** The name of the target a binary is: `tests/engine/a_test.exe` -> `a_test`. */
export const targetOf = (output: string) =>
  output.slice(output.lastIndexOf('/') + 1).replace(/\.exe$/, '');
