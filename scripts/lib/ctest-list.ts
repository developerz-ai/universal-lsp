/**
 * The tests of a configured tree as CTest lists them (`ctest --show-only=json-v1`): CTest is the
 * one inventory, its names, labels and regexes are what everybody selects tests by, and
 * scripts/ctest.ts runs what it lists.
 */
import { run } from './cmd.ts';
import { endOfSet } from './ctest-regex.ts';
import { REPO_ROOT } from './git.ts';

export class CtestListError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'CtestListError';
  }
}

/** A test as CTest lists it. */
export interface ListedTest {
  name: string;
  /** Absent for a test whose program was not built. */
  command?: string[];
  properties?: Array<{ name: string; value: unknown }>;
}

/** One test, and all that running it takes. */
export interface Test {
  /**
   * CTest's name: `<suite>.<gtest name>`, or what add_test said. Less the `# GetParam() = …` CMake
   * puts behind a parameterized one: the bytes of an object, other addresses at each listing.
   */
  name: string;
  /** What stands before the first dot of `name`: the target, for every gtest. */
  suite: string;
  /** gtest's name for it, from `--gtest_filter`. Undefined: not a gtest. */
  filter?: string;
  /** Empty when its program was not built. */
  argv: string[];
  cwd: string;
  env: Record<string, string>;
  /** Its output must match one, whatever its exit (PASS_REGULAR_EXPRESSION). */
  passes: string[];
  /** How many of the run's workers it takes (PROCESSORS). */
  slots: number;
  /** A process of its own, whatever its neighbours do (ISOLATED in tests/CMakeLists.txt). */
  isolated: boolean;
}

/** `ctest --show-only=json-v1` of `args`, as printed. */
export async function ctestList(args: string[], fds: number[] = []): Promise<string> {
  const argv = ['ctest', ...args, '--show-only=json-v1'];
  const listed = await run(argv, REPO_ROOT, undefined, undefined, fds);
  if (listed.code !== 0)
    throw new CtestListError(`\`${argv.join(' ')}\` exited ${listed.code}:\n${listed.stderr}`);
  return listed.stdout;
}

export function listedTests(json: string): ListedTest[] {
  let parsed: unknown;
  try {
    parsed = JSON.parse(json);
  } catch (error) {
    throw new CtestListError(
      `ctest --show-only=json-v1 printed what is no JSON (${(error as Error).message}): ` +
        json.slice(0, 200),
    );
  }
  const tests = (parsed as { tests?: unknown })?.tests;
  if (!Array.isArray(tests))
    throw new CtestListError(
      'ctest --show-only=json-v1 printed no `tests` array: is this a configured build?',
    );
  return tests as ListedTest[];
}

const FILTER = '--gtest_filter=';

/**
 * What ctest prints and no run is any different for: notes for a dashboard, the place a test is
 * defined at, for an editor (gtest_discover_tests writes it from CMake 4.2 on), and what orders
 * ctest's own runs. Of all test properties up to CMake 4.5 (cmake-properties(7)) there are no
 * more. ctest prints one it does not know itself too, so a new name says nothing: it is refused.
 */
const INFORMATION = [
  'ATTACHED_FILES',
  'ATTACHED_FILES_ON_FAIL',
  'COST',
  'DEF_SOURCE_LINE',
  'MEASUREMENT',
];

/**
 * What to run of `listed`, a disabled test left out. A property this runner does not know throws:
 * a test that asked for a timeout or a lock and got neither would pass for the wrong reason.
 */
export function testsOf(listed: readonly ListedTest[]): Test[] {
  return listed.flatMap(({ name: listedAs, command: argv = [], properties = [] }) => {
    const name = listedAs.replace(/ {2}# GetParam\(\) = [\s\S]*$/, '');
    const test: Test = {
      name,
      suite: name.split('.')[0] as string,
      argv,
      cwd: REPO_ROOT,
      env: {},
      passes: [],
      slots: 1,
      isolated: false,
    };
    const filter = argv.find((word) => word.startsWith(FILTER));
    if (filter !== undefined) test.filter = filter.slice(FILTER.length);
    for (const { name: property, value } of properties) {
      if (property === 'DISABLED') {
        if (value === true) return [];
      } else if (property === 'WORKING_DIRECTORY') test.cwd = value as string;
      else if (property === 'PROCESSORS') test.slots = value as number;
      else if (property === 'PASS_REGULAR_EXPRESSION') test.passes = value as string[];
      else if (property === 'LABELS') test.isolated = (value as string[]).includes('isolated');
      else if (property === 'ENVIRONMENT')
        for (const pair of value as string[]) {
          const at = pair.indexOf('=');
          test.env[pair.slice(0, at)] = pair.slice(at + 1);
        }
      // gtest_discover_tests sets it: what a skipped test prints. The recorder says it.
      else if (property !== 'SKIP_REGULAR_EXPRESSION' && !INFORMATION.includes(property))
        throw new CtestListError(
          `ctest gives '${name}' the property ${property}, which scripts/ctest.ts does not run ` +
            'by. Fix: teach testsOf (scripts/lib/ctest-list.ts), and the runner, what it means.',
        );
    }
    return [test];
  });
}

/**
 * `regex` once for each branch of its first alternation, at the top or in a group, as what only
 * the names that have this branch match: `^(a|b)\\.` is `^(a)\\.` and `^(b)\\.`. Where the group
 * repeats, the others may stand around it, `ab` has both of `(a|b)+`: `(a|b)*(a)(a|b)*`. Of a regex
 * with none, itself. A branch that matches nothing is a suite somebody named and never ran, and
 * its absence among the failures reads as a pass.
 */
export function alternativesOf(regex: string): string[] {
  interface Group {
    from: number;
    bars: number[];
    to: number;
    within?: Group;
  }
  const whole: Group = { from: 0, bars: [], to: regex.length };
  const open = [whole];
  const groups = [whole];
  for (let i = 0; i < regex.length; i++) {
    const c = regex[i];
    if (c === '\\') i++;
    else if (c === '[') i = Math.max(i, endOfSet(regex, i));
    else if (c === '(') {
      open.push({ from: i + 1, bars: [], to: regex.length, within: open.at(-1) });
      groups.push(open.at(-1) as Group);
    } else if (c === '|') open.at(-1)?.bars.push(i);
    else if (c === ')' && open.length > 1) (open.pop() as Group).to = i;
  }
  const first = groups.find(({ bars }) => bars.length > 0);
  if (first === undefined) return [regex];
  return [first.from - 1, ...first.bars].map((bar, i) => {
    let one = regex.slice(bar + 1, first.bars[i] ?? first.to);
    // Outwards: a group around it can repeat too.
    for (let group = first; group.within !== undefined; group = group.within) {
      const { from, to, within } = group;
      const [repeat = ''] = /^[?*+]/.exec(regex.slice(to + 1)) ?? [];
      const others = repeat === '' || repeat === '?' ? '' : `(${regex.slice(from, to)})*`;
      one =
        `${regex.slice(within.from, from - 1)}${others}(${one})${others}` +
        regex.slice(to + 1 + repeat.length, within.to);
    }
    return one;
  });
}
