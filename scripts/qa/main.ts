#!/usr/bin/env bun
/**
 * `bin/qa <command>` — dev-time QA against real repositories (plan 101 slice 22).
 * Never part of `bin/check` or the PR gate: it needs the network (corpus), docker,
 * codegraph or a model CLI, and its numbers are runner-noisy. deep.yml (scripts/lib/deep.ts)
 * runs the subset that needs none of those extras.
 */
import { cli, type Usage, usageExit, wantsHelp } from '../lib/cli.ts';
import { fail } from '../lib/log.ts';
import { QaError } from './lib/stats.ts';

const MANY: Usage['args'] = [0, Number.POSITIVE_INFINITY];

interface Command extends Usage {
  run(args: string[]): Promise<number>;
}

export const COMMANDS: Command[] = [
  {
    usage: 'bin/qa corpus [list | fetch [--pin] [name...]]',
    about: 'the pinned corpus: list it, fetch + verify tarballs',
    switches: ['--pin'],
    args: MANY,
    run: async (args) => (await import('./corpus.ts')).corpusMain(args),
  },
  {
    usage: 'bin/qa smoke [repo...]',
    about: 'init / status / sync / edit-sync / query mix per repo; table + JSON',
    args: MANY,
    run: async (args) => (await import('./smoke.ts')).smokeMain(args),
  },
  {
    usage: 'bin/qa big [project...] [--against <version|binary>]',
    about: "large public projects: cold index, an agent's questions, places held to the code",
    valued: ['--against'],
    args: MANY,
    run: async (args) => (await import('./big.ts')).bigMain(args),
  },
  {
    usage: 'bin/qa pull [project|directory...] [--commits N]',
    about: 'index an old commit, edit, pull, switch back: every edge as a fresh index has it',
    valued: ['--commits'],
    args: MANY,
    run: async (args) => (await import('./pull.ts')).pullMain(args),
  },
  {
    usage: 'bin/qa mcp [repo]',
    about: 'scripted MCP stdio session: shapes, bad args, cancellation, EOF exit',
    args: [0, 1],
    run: async (args) => (await import('./mcp.ts')).mcpMain(args),
  },
  {
    usage: 'bin/qa diff-codegraph [repo] [--symbols N]',
    about: 'same questions to ulsp and codegraph: Jaccard + triage lists',
    valued: ['--symbols'],
    args: [0, 1],
    run: async (args) => (await import('./diff-codegraph.ts')).diffMain(args),
  },
  {
    usage: 'bin/qa callers <directory> --as typescript|python [--functions N] [--seed S]',
    about: 'who calls this, of ulsp and codegraph, judged by the compiler-made SCIP index',
    valued: ['--as', '--functions', '--seed'],
    args: [1, 1],
    run: async (args) => (await import('./callers.ts')).callersMain(args),
  },
  {
    usage:
      'bin/qa renames <directory> --as typescript|python [--symbols N] [--seed S] [--against <version|ulsp>]',
    about: 'what a rename would write, judged by the same index: wrong, silent or needlessly open',
    valued: ['--as', '--symbols', '--seed', '--against'],
    args: [1, 1],
    run: async (args) => (await import('./renames.ts')).renamesMain(args),
  },
  {
    usage: 'bin/qa sweep [project...] --against <version|binary> [--symbols N]',
    about: 'renames applied to copies of the large projects by the last release and this build',
    valued: ['--against', '--symbols'],
    args: MANY,
    run: async (args) => (await import('./sweep.ts')).sweepMain(args),
  },
  {
    usage: 'bin/qa typing [directory] [--changes N] [--files N] [--seed S]',
    about: 'half-typed code of every language, indexed and asked about: does any end the process',
    valued: ['--changes', '--files', '--seed'],
    args: [0, 1],
    run: async (args) => (await import('./typing.ts')).typingMain(args),
  },
  {
    usage: 'bin/qa edited [project|directory...] [--files N] [--places N] [--seed S]',
    about: 'a comment at the end of an open file must change no answer about what is above it',
    valued: ['--files', '--places', '--seed'],
    args: MANY,
    run: async (args) => (await import('./edited.ts')).editedMain(args),
  },
  {
    usage: 'bin/qa python-names [projects] [--seed S] [--show N]',
    about: 'small Python projects drawn by a seed: which definition a name means, held to Python',
    valued: ['--seed', '--show'],
    args: [0, 1],
    run: async (args) => (await import('./python-names.ts')).pythonNamesMain(args),
  },
  {
    usage: 'bin/qa recall <repo...> [--names N]',
    about: 'of the files that call a function by a text search, how many ulsp names and proves',
    valued: ['--names'],
    args: [1, Number.POSITIVE_INFINITY],
    run: async (args) => (await import('./recall.ts')).recallMain(args),
  },
  {
    usage: 'bin/qa soak [minutes] [--repo r] [--clients N]',
    about: 'one MCP process, concurrent clients, edit storm; RSS slope + p99',
    valued: ['--repo', '--clients'],
    args: [0, 1],
    run: async (args) => (await import('./soak.ts')).soakMain(args),
  },
  {
    usage: 'bin/qa load [minutes] [--repos N] [--agents N]',
    about: 'one shared daemon, generated repos, agents that write then ask; p99 per repo',
    valued: ['--repos', '--agents'],
    args: [0, 1],
    run: async (args) => (await import('./load.ts')).loadMain(args),
  },
  {
    usage: 'bin/qa daemon-soak <repo...> [--minutes N] [--upgrade-from bin] [--watch-limit N]',
    about: 'real repos on one daemon for an hour: kills, upgrade, switches, offload; p99 per repo',
    valued: ['--minutes', '--agents', '--upgrade-from', '--watch-limit', '--idle-ms'],
    args: MANY,
    run: async (args) => (await import('./daemon-soak/run.ts')).daemonSoakMain(args),
  },
  {
    usage: 'bin/qa sandbox',
    about: 'the test binaries in a container with no compilers, git or network',
    run: async (args) => (await import('./sandbox.ts')).sandboxMain(args),
  },
  {
    usage: 'bin/qa evals [--dry-run] [--suite s] [--arm a] [--limit N] [--model m]',
    about: 'agent evals: grep-baseline / codegraph / ulsp arms',
    switches: ['--dry-run'],
    valued: ['--suite', '--arm', '--limit', '--model'],
    run: async (args) => (await import('./evals/run.ts')).evalsMain(args),
  },
  {
    usage: 'bin/qa tasks [set...] --model a,b [--runs N] [--task id] [--into file.json]',
    about: 'agent tasks a program can check, with and without ulsp (--dry-run, --report file)',
    switches: ['--dry-run'],
    valued: ['--model', '--arm', '--runs', '--task', '--into', '--report'],
    args: MANY,
    run: async (args) => (await import('./evals/tasks-run.ts')).tasksMain(args),
  },
  {
    usage: 'bin/qa truth [set...] [--write] [--jobs N]',
    about: "compute or verify the tasks' truths with the repo's own tests",
    switches: ['--write'],
    valued: ['--jobs'],
    args: MANY,
    run: async (args) => (await import('./evals/truth.ts')).truthMain(args),
  },
  {
    usage: 'bin/qa affected [set...] [--methods N] [--list] [--record]',
    about: 'the tests `affected` and `impact` list for a change, held to those that run the code',
    switches: ['--list', '--record'],
    valued: ['--methods'],
    args: MANY,
    run: async (args) => (await import('./ran/affected.ts')).affectedMain(args),
  },
  {
    usage: 'bin/qa judge [evals.json] [--model m]',
    about: 'score recorded eval answers against their rubrics (blind)',
    valued: ['--model'],
    args: [0, 1],
    run: async (args) => (await import('./evals/judge.ts')).judgeMain(args),
  },
  {
    usage: 'bin/qa scip <repo> [--refs N] [--explain] [--allow-project-build]',
    about:
      'definition/reference accuracy vs a SCIP index; gated on tests/corpus/scip/baseline.json',
    switches: ['--explain', '--allow-project-build'],
    valued: ['--refs'],
    args: [1, 1],
    run: async (args) => (await import('./scip.ts')).scipMain(args),
  },
  {
    usage: 'bin/qa all [repo...]',
    about: 'smoke on each (default 3), mcp on the first, diff-codegraph on the last',
    args: MANY,
    run: async (args) => (await import('./all.ts')).allMain(args),
  },
];

const commandName = ({ usage }: Command) => usage.split(' ')[1] ?? '';

function printCommands() {
  const width = Math.max(...COMMANDS.map(({ usage }) => usage.length));
  console.log('usage: bin/qa <command>\n');
  for (const { usage, about } of COMMANDS) console.log(`  ${usage.padEnd(width)}  ${about}`);
}

if (import.meta.main) {
  const [name = 'help', ...args] = Bun.argv.slice(2);
  if (name === 'help' || wantsHelp([name])) {
    printCommands();
    process.exit(0);
  }
  const command = COMMANDS.find((c) => commandName(c) === name);
  if (command === undefined)
    usageExit(`no command '${name}'`, `bin/qa ${COMMANDS.map(commandName).join(' | ')}`);
  // Each command reads its arguments itself; what it would not know stops here.
  cli(command, args);
  try {
    process.exit(await command.run(args));
  } catch (e) {
    if (!(e instanceof QaError)) throw e;
    fail(e.message);
    process.exit(2);
  }
}
