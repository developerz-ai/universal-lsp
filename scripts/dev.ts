#!/usr/bin/env bun
/**
 * bin/dev: build, run and inspect. Every command that writes a build tree holds
 * that tree's lock (scripts/lib/tree-lock.ts), takes this repository's turn to build
 * (scripts/lib/build-turn.ts) and sizes its workers from the memory this box may use
 * (scripts/lib/mem-budget.ts).
 */
import { existsSync, mkdirSync, readdirSync, statSync } from 'node:fs';

import { lockBuild, onRunner, takeTurn } from './lib/build-turn.ts';
import { cli, type Parsed, type Usage, usageExit, wantsHelp } from './lib/cli.ts';
import { attach, quietly, run, runOrThrow, stillRunning } from './lib/cmd.ts';
import { unreadable } from './lib/ctest-regex.ts';
import { fuzzArgv, fuzzTargets } from './lib/fuzz.ts';
import { TESTS } from './lib/gate.ts';
import { REPO_ROOT, workingTreeFiles } from './lib/git.ts';
import { fail, ok, step } from './lib/log.ts';
import { planEnv, planWorkers } from './lib/mem-budget.ts';
import { partArg, partOf } from './lib/part.ts';
import { runPool } from './lib/pool.ts';
import { presetNames } from './lib/presets.ts';
import { sourceTree } from './lib/source-tree.ts';
import { noSuite, suiteNames } from './lib/suite-names.ts';
import { languageParams, plainTests, suitesOf } from './lib/suites.ts';
import { lastFailed } from './lib/test-run.ts';
import { selectTargets } from './lib/test-targets.ts';
import { lockTree, type TreeLock } from './lib/tree-lock.ts';

interface Command extends Usage {
  /** Its arguments are read by the program it starts; only a leading --help is ours. */
  raw?: true;
  /** It compiles or runs tests: size the workers first. */
  builds?: true;
  run(parsed: Parsed, argv: string[]): Promise<unknown>;
}

// Held until the program that reads the tree is done: its caller awaits that inside the
// `using` scope. The name of the command only: an argument can be a credential.
const asked = () => `bin/dev ${process.argv[2]}`;
/** The same on a GitHub runner, for whoever does not want to wait; not of arguments that are another program's. */
const elsewhere = () =>
  COMMANDS.find((c) => commandName(c) === process.argv[2])?.raw
    ? undefined
    : onRunner(['bin/dev', ...process.argv.slice(2)]);
const lock = (tree: string) => lockBuild(tree, asked(), elsewhere());

/** A script of its own, on this terminal, its exit code ours. */
async function script(name: string, argv: string[]) {
  process.exit(await attach(['bun', 'run', `scripts/${name}.ts`, ...argv], REPO_ROOT));
}

async function configure(preset: string, held: TreeLock) {
  if (!existsSync(`${REPO_ROOT}/build/${preset}/build.ninja`))
    step(`configuring build/${preset} for the first time`);
  using _alive = stillRunning('configuring');
  await quietly(['cmake', '--preset', preset], REPO_ROOT, held.fds);
}

/**
 * A new checkout has no tree, and ninja re-runs cmake by itself for every file
 * cmake read except the presets.
 */
async function ensureConfigured(preset: string, held: TreeLock) {
  const changed = (path: string) =>
    statSync(`${REPO_ROOT}/${path}`, { throwIfNoEntry: false })?.mtimeMs ?? 0;
  if (changed(`build/${preset}/build.ninja`) <= changed('CMakePresets.json'))
    await configure(preset, held);
}

/**
 * Twenty failures a round, not one: each fix that waits for the next error costs a build. On a
 * runner all of them: nobody waits for its processors. Where
 * nobody watches, only what fails is printed: a line for each of 785 objects is 84 KB to read.
 *
 * No load limit (`-l`): it counts the load of every other process too, and starved the build
 * without a word. The memory budget (planWorkers) and `heavy` bound what a build takes.
 */
async function compile(preset: string, held: TreeLock, targets: string[] = []) {
  const ninja = [...(process.stdout.isTTY ? [] : ['--quiet']), '-k', process.env.CI ? '0' : '20'];
  using _alive = stillRunning('building');
  await runOrThrow(
    ['cmake', '--build', '--preset', preset, ...targets, '--', ...ninja],
    REPO_ROOT,
    held.fds,
  );
}

/**
 * Stops at a regex that finds nothing whatever is built. Before anything else: it used to be said
 * after a build of every target, 20 minutes, and after the wait for a turn.
 */
function refuseRegex(regex: string | undefined, usage: string) {
  const why = regex && (unreadable(regex) ?? noSuite(regex, suiteNames(sourceTree(REPO_ROOT))));
  if (why) usageExit(why, usage);
}

/**
 * Build what `regex` selects (scripts/lib/test-targets.ts), then run it; returns
 * the run's exit code. `golden` selects every suite that can rewrite its expectations, and
 * lists what changed while the tree was ours: another run's changes are not this one's.
 * `rerun` selects the tests that failed last time, by name (failedOf, scripts/lib/test-run.ts).
 */
async function test(
  preset: string,
  regex: string | undefined,
  { golden = false, rerun = false } = {},
): Promise<number> {
  using held = await lock(preset);
  const before = golden ? await goldenFiles() : undefined;
  await ensureConfigured(preset, held);
  const tree = `${REPO_ROOT}/build/${preset}`;
  let pattern = regex;
  let targets: string[] = [];
  if (rerun) {
    const failed = lastFailed(tree);
    if (failed.length === 0) {
      ok(`no test of build/${preset} failed in the last run: nothing to run again`);
      return 0;
    }
    const suites = new Set(failed.map((name) => name.split('.')[0]?.replace(/_NOT_BUILT$/, '')));
    pattern = `^(${[...suites].sort().join('|')})(\\.|$)`;
  }
  if (pattern !== undefined || golden) {
    // The database and the test files are only as new as the last configure.
    const refresh = ['cmake', '--build', '--preset', preset, '--target', 'build.ninja'];
    await quietly(refresh, REPO_ROOT, held.fds);
    const suites = suitesOf(`${tree}/compile_commands.json`);
    if (suites.length === 0) {
      fail(
        `build/${preset}/compile_commands.json names no test suite, so nothing says what to build ` +
          `for '${pattern}'. Fix: bin/dev build ${preset}, then the same command; the reader is ` +
          'suitesOf in scripts/lib/suites.ts',
      );
      process.exit(1);
    }
    const writers = suites.filter((suite) => suite.golden).map((suite) => suite.target);
    pattern ??= `^(${writers.sort().join('|')})\\.`;
    const selected = selectTargets(pattern, suites, plainTests(tree), languageParams());
    if (selected.kind === 'none') {
      fail(
        `no test in tests/ matches '${selected.regex}'. A name is <target>.<Suite>.<Test>, and case ` +
          `counts. Find it: grep -rnE 'TEST(_F|_P)?\\(.*<word>' tests/`,
      );
      process.exit(1);
    }
    if (selected.kind === 'targets') {
      step(`building ${selected.targets.length} suite(s): ${selected.targets.join(' ')}`);
      targets = ['--target', ...selected.targets];
    } else step(`building every target: ${selected.reason}`);
  }
  await compile(preset, held, targets);
  const select = pattern === undefined ? [] : ['-R', pattern];
  const code = await attach(
    [...TESTS, '--preset', preset, ...(rerun ? ['--rerun-failed'] : select)],
    REPO_ROOT,
  );
  if (before !== undefined) await listChanges(before, held);
  return code;
}

/** Every file a golden suite may write, by content. */
async function goldenFiles(): Promise<Map<string, string>> {
  const files = (await workingTreeFiles()).filter((f) => /^(?:tests|docs)\//.test(f));
  const hash = async (file: string) => {
    const at = Bun.file(`${REPO_ROOT}/${file}`);
    return (await at.exists()) ? Bun.hash(await at.bytes()).toString() : 'deleted';
  };
  return new Map(await Promise.all(files.map(async (f) => [f, await hash(f)] as const)));
}

async function listChanges(before: Map<string, string>, held: TreeLock) {
  const changedNow = async () =>
    [...(await goldenFiles())].filter(([file, hash]) => before.get(file) !== hash).map(([f]) => f);
  // A suite prints a page's tables without the padding ours have.
  const pages = (await changedNow()).filter((file) => file.startsWith('docs/'));
  if (pages.length > 0)
    await quietly(['bun', 'run', 'scripts/format.ts', ...pages], REPO_ROOT, held.fds);
  const changed = await changedNow();
  if (changed.length === 0) ok('every golden file already matched: nothing changed');
  else {
    step(`${changed.length} file(s) changed under tests/ and docs/ while the goldens ran:`);
    for (const file of changed) console.log(`   ${file}`);
    console.log('\nReview every line before you commit it: git diff -- tests/ docs/');
  }
}

async function fuzz(usage: string, { args: [name = '', secs = '60'], values }: Parsed) {
  if (!/^[1-9]\d*$/.test(secs)) usageExit(`'${secs}' is not a number of seconds`, usage);
  const part = partArg(values['--part'], usage);
  const all = fuzzTargets(name);
  if (all.length === 0) usageExit(`no fuzz target '${name}': ${fuzzTargets().join(', ')}`, usage);
  if (part.total > all.length)
    usageExit(`${part.total} parts of ${all.length} target(s): one would fuzz nothing`, usage);
  const targets = partOf(all, part);
  using held = await lock('fuzz');
  await configure('fuzz', held);
  await compile('fuzz', held, ['--target', ...targets]);
  const argvs = targets.map((target) => fuzzArgv(target, secs));
  // Alone it keeps the terminal. Side by side each takes one core, and its output comes
  // whole, at its end.
  if (argvs.length === 1) process.exit(await attach(argvs[0] as string[], REPO_ROOT, held.fds));
  const codes = await runPool(argvs, planWorkers().build, async (argv) => {
    step(argv.join(' '));
    const result = await run(argv, REPO_ROOT, undefined, undefined, held.fds);
    if (result.code === 0) ok(`${argv[0]}: ${secs} s, no finding`);
    else {
      console.error(`${result.stdout}${result.stderr}`.trimEnd());
      fail(`${argv[0]} exited ${result.code}; its input is in tmp/fuzz/crashes`);
    }
    return result.code;
  });
  process.exit(codes.some((code) => code !== 0) ? 1 : 0);
}

/**
 * Where one `ulsp` command spends its instructions. callgrind, not perf: it needs no
 * kernel permission (Ubuntu denies perf to a user by default) and two runs agree.
 */
async function profile(argv: string[]) {
  using held = await lock('bench');
  await configure('bench', held);
  await compile('bench', held, ['--target', 'ulsp']);
  if (Bun.which('valgrind') === null) {
    fail('bin/dev profile runs valgrind, which is not installed. Fix: sudo apt install valgrind');
    process.exit(1);
  }
  const dir = `tmp/profile/${new Date().toISOString().replace(/[:.]/g, '-')}-${process.pid}`;
  mkdirSync(`${REPO_ROOT}/${dir}`, { recursive: true });
  step('running ulsp under callgrind, about 50 times slower than without');
  const valgrind = ['valgrind', '--quiet', '--tool=callgrind', '--trace-children=yes'];
  const code = await attach(
    [...valgrind, `--callgrind-out-file=${dir}/%p.callgrind`, 'build/bench/ulsp', ...argv],
    REPO_ROOT,
    held.fds,
  );
  for (const file of readdirSync(`${REPO_ROOT}/${dir}`)) {
    const report = await run(['callgrind_annotate', `${dir}/${file}`], REPO_ROOT);
    if (report.code !== 0) throw new Error(`callgrind_annotate ${dir}/${file}: ${report.stderr}`);
    const rows = report.stdout.replaceAll(`${REPO_ROOT}/`, '').split('\n');
    const top = rows.findIndex((row) => row.includes('file:function'));
    console.log(`\n${rows.slice(top, top + 22).join('\n')}`);
    console.log(`\nCallers and callees: callgrind_annotate --tree=both ${dir}/${file}`);
  }
  process.exit(code);
}

/**
 * Always a fresh throwaway tree, never build/dev: a build tree remembers
 * ULSP_DEPS_OFFLINE and CPM_SOURCE_CACHE from its last configure, so a failed offline
 * configure would make the prefetch offline too. The system GoogleTest is hidden so the
 * pinned one is fetched and checked like every other pin.
 */
async function deps(offline: boolean) {
  using held = await lockTree('deps', asked());
  await runOrThrow(
    [
      ...['cmake', '--preset', 'dev', '--fresh', '-B', 'build/deps'],
      `-DULSP_DEPS_OFFLINE=${offline ? 'ON' : 'OFF'}`,
      '-DCMAKE_DISABLE_FIND_PACKAGE_GTest=ON',
    ],
    REPO_ROOT,
    held.fds,
  );
  if (offline) ok('offline-check: every dependency is cached');
  const cache = await run(['cmake', '-N', '-L', 'build/deps'], REPO_ROOT);
  ok(`dependency cache: ${/^CPM_SOURCE_CACHE:PATH=(.*)$/m.exec(cache.stdout)?.[1]}`);
}

/** The `run` of the commands that take a regex or --rerun-failed: the suite of `preset`, or a part. */
const suiteOf = (preset: string) =>
  async function run(this: Command, { args: [regex], switches }: Parsed) {
    const rerun = switches.has('--rerun-failed');
    if (rerun && regex !== undefined) usageExit('--rerun-failed selects by itself', this.usage);
    refuseRegex(regex, this.usage);
    process.exit(await test(preset, regex, { rerun }));
  };

/** In the order `bin/dev help` prints them. The first word after bin/dev is the name. */
export const COMMANDS: Command[] = [
  {
    usage: 'bin/dev build [preset]',
    about: 'configure + build (dev | dev-lite | asan | tsan | fuzz | trace | bench | release)',
    args: [0, 1],
    builds: true,
    async run({ args: [preset = 'dev'] }) {
      const known = await presetNames();
      if (!known.includes(preset))
        usageExit(`no preset '${preset}': CMakePresets.json has ${known.join(', ')}`, this.usage);
      using held = await lock(preset);
      await configure(preset, held);
      await compile(preset, held);
      ok(`build/${preset} is up to date`);
    },
  },
  {
    usage: 'bin/dev test [regex | --rerun-failed]',
    about: 'the whole suite, or build and run only what a ctest regex selects or failed last time',
    args: [0, 1],
    switches: ['--rerun-failed'],
    builds: true,
    run: suiteOf('dev'),
  },
  {
    usage: 'bin/dev asan [regex | --rerun-failed]',
    about: 'the same under ASan + UBSan (clang)',
    args: [0, 1],
    switches: ['--rerun-failed'],
    builds: true,
    run: suiteOf('asan'),
  },
  {
    usage: 'bin/dev tsan [regex | --rerun-failed]',
    about: 'the same under ThreadSanitizer',
    args: [0, 1],
    switches: ['--rerun-failed'],
    builds: true,
    run: suiteOf('tsan'),
  },
  {
    usage: 'bin/dev golden [regex]',
    about: 'rewrite the golden files (all, or those of the tests a regex selects) and list them',
    args: [0, 1],
    builds: true,
    async run({ args: [regex] }) {
      refuseRegex(regex, this.usage);
      process.env.ULSP_UPDATE_GOLDEN = '1';
      process.exit(await test('dev', regex, { golden: true }));
    },
  },
  {
    usage: 'bin/dev fuzz <target>|graph-lite|all [seconds] [--part <index>/<total>]',
    about:
      'one libFuzzer target under ASan + UBSan for 60 s, or those of graph-lite or every one, side ' +
      'by side, or a part of them; crashes land in tmp/fuzz/crashes',
    args: [1, 2],
    valued: ['--part'],
    builds: true,
    run(parsed) {
      return fuzz(this.usage, parsed);
    },
  },
  {
    usage: 'bin/dev run <target> [args...]',
    about: 'build one binary of the dev preset and run it with args',
    raw: true,
    builds: true,
    async run(_, [target, ...argv]) {
      if (target === undefined) usageExit('a target is missing', this.usage);
      using held = await lockTree('dev', asked());
      {
        // Given back before the program starts: it may be a server, and run for hours.
        using turn = await takeTurn(asked());
        const both = { ...held, fds: [...held.fds, ...turn.fds] };
        await ensureConfigured('dev', both);
        await compile('dev', both, ['--target', target]);
      }
      process.exit(await attach([`build/dev/${target}`, ...argv], REPO_ROOT, held.fds));
    },
  },
  {
    usage: 'bin/dev bench [args...]',
    about: 'build the bench preset and run graph_lite_bench with args',
    raw: true,
    builds: true,
    async run(_, argv) {
      using held = await lock('bench');
      await configure('bench', held);
      await compile('bench', held);
      const bench = 'build/bench/graph-lite/graph_lite_bench';
      process.exit(await attach([bench, ...argv], REPO_ROOT, held.fds));
    },
  },
  {
    usage: 'bin/dev profile <ulsp args...>',
    about: 'where one ulsp command spends its instructions, function by function (callgrind)',
    raw: true,
    builds: true,
    async run(_, argv) {
      if (argv.length === 0) usageExit('the ulsp command to profile is missing', this.usage);
      await profile(argv);
    },
  },
  {
    usage: 'bin/dev parse [files...]',
    about:
      'does the compiler read them? The given C++ files or the changed ones, seconds each and ' +
      'no build; without a build tree, with the flags of another worktree',
    raw: true,
    run: (_, argv) => script('parse', argv),
  },
  {
    usage: 'bin/dev tidy [--changed | --all | --files <paths>]',
    about:
      'clang-tidy in parallel: what the change reaches (default), everything, or, without a ' +
      'build, those files',
    raw: true,
    builds: true,
    async run(_, argv) {
      if (argv.includes('--files')) {
        // Its database and its cache are of this tree. No turn: it reads as parse does.
        using _held = await lockTree('dev', asked());
        await script('tidy', argv);
      }
      using held = await lock('dev');
      await configure('dev', held);
      await compile('dev', held, ['--target', 'ulsp_generated']);
      await script('tidy', argv);
    },
  },
  {
    usage: 'bin/dev build-times [N] [preset | --trace]',
    about: 'the N slowest compiles of a build tree; --trace: which headers cost the most (clang)',
    raw: true,
    run: (_, argv) => script('build-times', argv),
  },
  {
    usage: 'bin/dev clean [preset | --all | --stale] [--dry-run]',
    about:
      'delete a build tree (default dev), all of them, or whatever has gone stale. ' +
      'EVERYTHING inside a build tree goes, your own notes and files too',
    raw: true,
    run: (_, argv) => script('clean', argv),
  },
  {
    usage: 'bin/dev disk',
    about: 'what holds the disk space, across every worktree, and the command that frees each',
    raw: true,
    run: (_, argv) => script('disk', argv),
  },
  {
    usage: 'bin/dev deps [--offline-check]',
    about: 'fetch every pinned dependency into the CPM cache, or prove the cache is enough',
    switches: ['--offline-check'],
    run: ({ switches }) => deps(switches.has('--offline-check')),
  },
  {
    usage: 'bin/dev doctor [--fix] [--timings]',
    about:
      'one row per thing that can drift; --fix writes a stale compile database anew and quarantines merged worktrees, --timings times the loops',
    raw: true,
    run: (_, argv) => script('doctor', argv),
  },
  {
    usage: 'bin/dev worktree add <branch> [--from <branch>] | list | rm <name> [--dry-run]',
    about:
      'a second branch in flight, or a workstream of a large one, under .claude/worktrees. rm deletes its build trees, ' +
      'node_modules/ and .cache/clangd/, EVERYTHING in them included, and puts the rest aside',
    raw: true,
    run: (_, argv) => script('worktree', argv),
  },
  {
    usage: 'bin/dev profile-release',
    about:
      'take the profile of the release binary anew, on a runner of each system: PUBLIC for good',
    raw: true,
    run: (_, argv) => script('profile-release', argv),
  },
  {
    usage: 'bin/dev remote [--preset dev|asan|release] [--commit <branch>@<sha>] <command>',
    about:
      'one command on a GitHub runner, on this checkout with its uncommitted changes; what it writes to $OUT comes back. ' +
      'All of it is public for good',
    raw: true,
    run: (_, argv) => script('remote', argv),
  },
  {
    usage: 'bin/dev prove <file>',
    about:
      'a list of those, `[!] <branch> <sha> [--preset p] <command>` a line, each from its commit, side by side: ' +
      'how each ended, and why a red one did',
    raw: true,
    run: (_, argv) => script('prove', argv),
  },
  {
    usage: 'bin/dev help',
    about: 'this list, and every other command of the repo',
    run: () => script('help', []),
  },
];

export const commandName = ({ usage }: Command) => usage.split(' ')[1] ?? '';

if (import.meta.main) {
  // Alone it lists the commands: a build is asked for by name.
  const [name = 'help', ...argv] = process.argv.slice(2);
  if (wantsHelp([name])) await script('help', []);
  const command = COMMANDS.find((c) => commandName(c) === name);
  if (command === undefined)
    usageExit(`no command '${name}'`, `bin/dev ${COMMANDS.map(commandName).join(' | ')}`);
  // `bin/dev run ulsp --help` asks ulsp: of a raw command's arguments only the first can be ours.
  const own = command.raw ? argv.slice(0, 1).filter((arg) => wantsHelp([arg])) : argv;
  const parsed = cli(command, own);
  if (command.builds) Object.assign(process.env, planEnv(planWorkers()));
  await command.run(parsed, argv);
}
