import { relative, resolve, sep } from 'node:path';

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

export function inventoryProblems(doc: string, inventory: CtestInventory, root: string): string[] {
  const files = inventory.backtraceGraph.files.map((file) =>
    relative(root, resolve(root, file)).split(sep).join('/'),
  );
  const refs = [...cutoverRows(doc)].flatMap(([item, text]) => referencesIn(item, text));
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
      : enabled.some(
          (test) =>
            test.name.endsWith(`.${name}`) && test.command?.includes(`--gtest_filter=${name}`),
        );
    return found
      ? []
      : [`#${item} ${path}::${name} has no enabled registration in the configured CTest suite`];
  });
}

if (import.meta.main) {
  const result = await run(['ctest', '--preset', 'dev', '--show-only=json-v1'], REPO_ROOT);
  if (result.code !== 0)
    throw new Error(`Unable to list configured CTest tests: ${result.stderr.trim()}`);
  const doc = await Bun.file(resolve(REPO_ROOT, CUTOVER_DOC)).text();
  const problems = inventoryProblems(doc, JSON.parse(result.stdout), REPO_ROOT);
  if (problems.length) {
    console.error(problems.join('\n'));
    process.exit(1);
  }
}
