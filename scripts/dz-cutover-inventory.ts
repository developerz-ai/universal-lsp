import { isAbsolute, relative, resolve, sep } from 'node:path';

import {
  type BuildGraph,
  buildGraph,
  defaultOutputs,
  ownSources,
  targetOf,
} from './lib/build-graph.ts';
import { run } from './lib/cmd.ts';
import { CUTOVER_DOC, cutoverRows, referencesIn } from './lib/dz-cutover.ts';
import { REPO_ROOT } from './lib/git.ts';

interface CtestInventory {
  backtraceGraph: {
    files: string[];
    nodes: Array<{ file: number; parent?: number }>;
  };
  tests: Array<{
    name: string;
    backtrace: number | null;
    command?: string[];
    properties?: Array<{ name: string; value: unknown }>;
  }>;
}

type CompiledSources = Map<string, Set<string>>;
const slash = (path: string): string => path.split(sep).join('/');
const references = (doc: string) =>
  [...cutoverRows(doc)].flatMap(([item, text]) => referencesIn(item, text));

function gtestExecutable(test: CtestInventory['tests'][number], name: string): string | undefined {
  return test.name.endsWith(`.${name}`) && test.command?.includes(`--gtest_filter=${name}`)
    ? test.command[0]
    : undefined;
}

function explicitNinjaInputs(text: string): Map<string, string[]> {
  const targets = new Map<string, string[]>();
  let inputs: string[] | undefined;
  let reading = false;
  for (const line of text.split(/\r?\n/)) {
    if (/^\S.*:$/.test(line)) {
      inputs = [];
      targets.set(line.slice(0, -1), inputs);
      reading = false;
    } else if (line.startsWith('  input: ')) {
      reading = true;
    } else if (line.startsWith('  outputs:')) {
      reading = false;
    } else if (reading && /^ {4}[^|]/.test(line)) {
      inputs?.push(line.slice(4));
    }
  }
  return targets;
}

export async function compiledSources(
  doc: string,
  inventory: CtestInventory,
  root: string,
): Promise<CompiledSources> {
  const build = resolve(root, 'build/dev');
  const names = references(doc).flatMap(({ path, name }) =>
    path.endsWith('.cpp') && name ? [name] : [],
  );
  const executables = new Set<string>();
  for (const test of inventory.tests) {
    for (const name of names) {
      const executable = gtestExecutable(test, name);
      if (!executable) continue;
      const path = relative(build, executable);
      if (path && !path.startsWith(`..${sep}`) && path !== '..' && !isAbsolute(path))
        executables.add(slash(path));
    }
  }
  const query = async (targets: string[]) => {
    if (targets.length === 0) return new Map<string, string[]>();
    const result = await run(['ninja', '-t', 'query', ...targets], build);
    if (result.code !== 0)
      throw new Error(`Unable to inspect configured Ninja inputs: ${result.stderr.trim()}`);
    return explicitNinjaInputs(result.stdout);
  };
  // The dev preset uses Ninja. Walk the executable's actual linker inputs to
  // each compiled object's source, rather than inferring ownership by suite name.
  const linked = await query([...executables]);
  const objects = new Set(
    [...linked.values()].flatMap((inputs) => inputs.filter((path) => /\.(?:o|obj)$/.test(path))),
  );
  const sources = await query([...objects]);
  return new Map(
    [...linked].map(([binary, inputs]) => [
      slash(resolve(build, binary)),
      new Set(
        inputs.flatMap((object) =>
          (sources.get(object) ?? []).map((file) => slash(relative(root, resolve(build, file)))),
        ),
      ),
    ]),
  );
}

/**
 * The sources that only suites this tree has not built compile: ctest lists such a suite as
 * `<suite>_NOT_BUILT`, none of its tests. In CI another shard builds it, and answers for them
 * there. Not a source that a suite built here compiles too: each of two such shards would leave
 * a test that neither registers to the other.
 */
export function unbuiltSources(
  inventory: CtestInventory,
  graph: BuildGraph,
  root: string,
): Set<string> {
  const unbuilt = new Set(
    inventory.tests
      .filter(({ name }) => name.endsWith('_NOT_BUILT'))
      .map(({ name }) => name.slice(0, -'_NOT_BUILT'.length)),
  );
  const sources = (built: boolean) =>
    defaultOutputs(graph)
      .filter((output) => built !== unbuilt.has(targetOf(output)))
      .flatMap((output) => ownSources(graph, output))
      .map((file) => slash(relative(root, resolve(root, 'build/dev', file))));
  const here = new Set(sources(true));
  return new Set(sources(false).filter((file) => !here.has(file)));
}

export function inventoryProblems(
  doc: string,
  inventory: CtestInventory,
  root: string,
  compiled: CompiledSources = new Map(),
  unbuilt: ReadonlySet<string> = new Set(),
): string[] {
  const files = inventory.backtraceGraph.files.map((file) =>
    slash(relative(root, resolve(root, file))),
  );
  const refs = references(doc);
  const registeredIn = (test: CtestInventory['tests'][number], path: string) => {
    for (
      let backtrace: number | undefined = test.backtrace ?? undefined;
      backtrace !== undefined;
    ) {
      const node: CtestInventory['backtraceGraph']['nodes'][number] | undefined =
        inventory.backtraceGraph.nodes[backtrace];
      if (!node) return false;
      if (files[node.file] === path) return true;
      backtrace = node.parent;
    }
    return false;
  };
  const enabled = inventory.tests.filter(
    (test) => !test.properties?.some(({ name, value }) => name === 'DISABLED' && value === true),
  );
  return refs.flatMap(({ item, path, name }) => {
    if (!name || !(path.endsWith('CMakeLists.txt') || path.endsWith('.cpp'))) return [];
    const found = path.endsWith('CMakeLists.txt')
      ? enabled.some((test) => test.name === name && registeredIn(test, path))
      : enabled.some((test) => {
          const executable = gtestExecutable(test, name);
          return executable !== undefined && compiled.get(slash(executable))?.has(path);
        });
    return found || unbuilt.has(path)
      ? []
      : [`#${item} ${path}::${name} has no enabled registration in the configured CTest suite`];
  });
}

if (import.meta.main) {
  const result = await run(['ctest', '--preset', 'dev', '--show-only=json-v1'], REPO_ROOT);
  if (result.code !== 0)
    throw new Error(`Unable to list configured CTest tests: ${result.stderr.trim()}`);
  const doc = await Bun.file(resolve(REPO_ROOT, CUTOVER_DOC)).text();
  const inventory: CtestInventory = JSON.parse(result.stdout);
  const compiled = await compiledSources(doc, inventory, REPO_ROOT);
  const graph = buildGraph(await Bun.file(resolve(REPO_ROOT, 'build/dev/build.ninja')).text());
  const unbuilt = unbuiltSources(inventory, graph, REPO_ROOT);
  const problems = inventoryProblems(doc, inventory, REPO_ROOT, compiled, unbuilt);
  if (problems.length) {
    console.error(problems.join('\n'));
    process.exit(1);
  }
}
