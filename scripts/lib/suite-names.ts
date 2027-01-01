/**
 * The names that ctest's tests begin with, read from the CMake files: `bin/dev test ^engine_mpc`
 * is refused before it waits for its turn and configures a tree, where scripts/lib/test-targets.ts
 * can say so only after both.
 */
import { filesRead } from './cmake-read.ts';
import { alternativesOf } from './ctest-list.ts';
import { literalStart } from './ctest-regex.ts';
import type { SourceTree } from './source-tree.ts';

export interface SuiteName {
  name: string;
  /**
   * What may stand behind it: `.<Suite>.<Test>` of a gtest binary, nothing of a bare add_test, and
   * anything where only a configure knows the rest.
   */
  goesOn: 'tests' | 'no' | 'unknown';
}

const ADDS = ['ulsp_add_test', 'gtest_discover_tests', 'add_test'];

/** Of `ulsp_add_test(a ..)`, `gtest_discover_tests(a ..)`, `add_test(NAME a ..)` and `add_test(a ..)`. */
export function suiteNames(tree: SourceTree): SuiteName[] {
  const functions: string[] = []; // that are open, the innermost last
  return [...filesRead(tree).values()].flat().flatMap(({ name: command, args }): SuiteName[] => {
    if (/^(?:function|macro)$/i.test(command)) functions.push(args[0]?.[0] ?? '');
    else if (/^end(?:function|macro)$/i.test(command)) functions.pop();
    if (!ADDS.includes(command)) return [];
    const plain = command === 'add_test';
    // A keyword where it comes first alone: behind the name it is an argument of the command.
    const written = args[plain && args[0]?.[0] === 'NAME' ? 1 : 0] ?? [];
    return written.flatMap((all): SuiteName[] => {
      const [name = ''] = all.split('$');
      // All of the name is an argument. Of ulsp_add_test itself its calls say it, of any other function
      // nobody does before the configure, and then no name is known to be none.
      if (name === '' && ADDS.includes(functions.at(-1) ?? '')) return [];
      if (name !== all) return [{ name, goesOn: 'unknown' }];
      return [{ name, goesOn: plain ? 'no' : 'tests' }];
    });
  });
}

const begins = (start: string, { name, goesOn }: SuiteName) =>
  name.startsWith(start) ||
  (goesOn === 'tests' && start.startsWith(`${name}.`)) ||
  (goesOn === 'unknown' && start.startsWith(name));

/** Why a branch of `regex` finds no test whatever is built: no name begins as it asks. */
export function noSuite(regex: string, names: readonly SuiteName[]): string | undefined {
  for (const branch of alternativesOf(regex)) {
    const start = literalStart(branch);
    if (start === undefined || names.some((name) => begins(start, name))) continue;
    return (
      `no suite in tests/ begins with '${start}', which '${regex}' asks for. ` +
      `Find it: grep -rn 'add_test(' tests --include=CMakeLists.txt`
    );
  }
  return undefined;
}
