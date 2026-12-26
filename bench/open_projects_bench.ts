// Memory with several projects open at once: ulsp and CodeGraph
// (docs/engine/compared-with-codegraph.md).
//
//   bun run bench/open_projects_bench.ts <folder of checkouts> --ulsp <ulsp> --codegraph <codegraph> \
//       [--repos gin,okhttp] [--rounds 3] [--from-nothing] [--json <out.json>]
//
// An ordinary day: every project was indexed earlier, and nothing runs. Then the projects are
// opened one by one, each by an agent of its own (`<tool> serve --mcp`, started in the project)
// that asks one `explore` question and stays. After each, the memory of every process of that tool
// is added up: launchers, helpers and daemons. Every round starts those processes anew. With all of them open the same kinds of question are
// timed, 20 names a project; a question counts where both tools answered it.
//
// `--from-nothing` opens them without any index, which ulsp then builds itself. CodeGraph is left
// out there: it asks for `codegraph init` first, which is another process and ends.
//
// The tools run one at a time and swap who goes first every round. Linux only: it reads /proc.
import { spawnSync } from 'node:child_process';
import { realpathSync, writeFileSync } from 'node:fs';
import { loadavg } from 'node:os';
import { join } from 'node:path';

import { cli } from '../scripts/lib/cli.ts';
import { scratchDir } from '../scripts/lib/scratch.ts';
import { median, percentile } from '../scripts/qa/lib/stats.ts';
import { markdownTable } from '../scripts/qa/lib/table.ts';
import { copyProject, envFor, freshHome, memoryOf, startRun } from './apart.ts';
import { type Arm, order, REPOS, versionOf } from './codegraph_bench.ts';
import { definedOnce, readSources, WORDS } from './questions.ts';
import { Session } from './session.ts';

const NAMES = 20;
/** After an answer, before the memory is read: what the answer needed is given back by then. */
const SETTLE_MS = 6_000;
/** And once more, in the first round, with nobody asking. */
const IDLE_MS = 60_000;
const KINDS = ['explore', 'search', 'callers'] as const;
type Kind = (typeof KINDS)[number];

/**
 * The names asked about, by rule: functions defined exactly once, of more than one word and called
 * from two files or more, spread evenly over the alphabet.
 */
export function pickNames(sources: ReadonlyMap<string, string>, most = NAMES): string[] {
  const fit = [...definedOnce(sources)]
    .filter(([name, files]) => WORDS.test(name) && files.size >= 2)
    .map(([name]) => name);
  const count = Math.min(most, fit.length);
  return Array.from({ length: count }, (_, i) => fit[Math.floor((i * fit.length) / count)] ?? '');
}

/** The same question to each: the tool's name and its arguments. ulsp gives its unproven uses too. */
export function question(arm: Arm, kind: Kind, name: string): [tool: string, args: object] {
  if (arm === 'codegraph')
    return [`codegraph_${kind}`, kind === 'callers' ? { symbol: name } : { query: name }];
  if (kind !== 'callers') return [kind, { query: name }];
  return ['relations', { handle: name, direction: 'callers', allow_heuristic: true }];
}
/** An answer given while files are still being read. */
export const unfinished = (text: string) => /^status: partial\b|\bretry_after/m.test(text);
/** Whether a reply is an answer: "nothing uses it" is one, "which of the two?" and "unknown" are not. */
export const answers = (arm: Arm, text: string) =>
  arm === 'ulsp' ? text.startsWith('status: ok\n') : !/^Symbol ".*" not found/.test(text);

interface Reading extends ReturnType<typeof memoryOf> {
  arm: Arm;
  round: number;
  open: number;
  idle: boolean;
  load: number;
}
interface Timed {
  arm: Arm;
  round: number;
  repo: string;
  kind: Kind;
  name: string;
  ms: number;
  answered: boolean;
}
/** The questions that both tools answered every time: a reply that is no answer is a fast one. */
export function answeredByBoth<T extends Pick<Timed, 'repo' | 'kind' | 'name' | 'answered'>>(
  timed: readonly T[],
): T[] {
  const key = ({ repo, kind, name }: T) => `${repo} ${kind} ${name}`;
  const not = new Set(timed.filter((t) => !t.answered).map(key));
  return timed.filter((t) => !not.has(key(t)));
}
const MB = 1e6;

if (import.meta.main) {
  const { args, values, switches } = cli({
    usage:
      'bun run bench/open_projects_bench.ts <folder of checkouts> --ulsp <ulsp> ' +
      '--codegraph <codegraph> [--repos gin,okhttp] [--rounds 3] [--from-nothing] [--json <out.json>]',
    about: 'Reads the memory of ulsp and CodeGraph as projects are opened one by one.',
    switches: ['--from-nothing'],
    valued: ['--ulsp', '--codegraph', '--repos', '--rounds', '--json'],
    args: [1, 1],
  });
  const bin = { ulsp: values['--ulsp'] ?? 'ulsp', codegraph: values['--codegraph'] ?? 'codegraph' };
  const rounds = Number(values['--rounds'] ?? 3);
  const fromNothing = switches.has('--from-nothing');
  const wanted = values['--repos']?.split(',');
  const repos = REPOS.filter((r) => !wanted || wanted.includes(r.dir)).map(({ dir, ext }) => {
    const from = realpathSync(join(args[0] ?? '', dir));
    return { dir, from, names: pickNames(readSources(from, ext)) };
  });
  const environment = (home: string, mark: string) => ({
    ...envFor(home, mark),
    CODEGRAPH_MCP_TOOLS: 'explore,search,callers', // by default it offers only the first
  });

  const readings: Reading[] = [];
  const timed: Timed[] = [];
  /** One tool's copies of the projects and its home, indexed unless ulsp is to do that itself. */
  const prepare = (arm: Arm, dir: string) => {
    const home = freshHome(join(dir, 'home'));
    const copies = repos.map((repo) => copyProject(repo.from, join(dir, repo.dir)));
    if (fromNothing) return { home, copies };
    using run = startRun();
    for (const cwd of copies) {
      const init = spawnSync(bin[arm], arm === 'ulsp' ? ['init'] : ['init', '--yes'], {
        cwd,
        env: environment(home, run.mark),
        encoding: 'utf8',
      });
      if (init.status !== 0) throw new Error(`${arm} init: ${init.stderr || init.stdout}`);
    }
    return { home, copies };
  };
  const started = new Date().toISOString();
  using scratch = scratchDir('open-projects-');
  const indexed = new Map<Arm, ReturnType<typeof prepare>>();
  for (let round = 1; round <= rounds; round++)
    for (const arm of order(round).filter((a) => a === 'ulsp' || !fromNothing)) {
      const place = fromNothing ? `${arm}-${round}` : arm;
      const { home, copies } = indexed.get(arm) ?? prepare(arm, join(scratch.dir, place));
      if (!fromNothing) indexed.set(arm, { home, copies });

      using run = startRun();
      const read = (open: number, idle: boolean) => {
        const now = { arm, round, open, idle, load: loadavg()[0] ?? 0, ...memoryOf(run.mark) };
        readings.push(now);
        console.error(
          `${round} ${arm} ${open} open${idle ? ', idle' : ''}: ` +
            `${(now.bytes / MB).toFixed(0)} MB, ${now.processes} processes`,
        );
      };
      const sessions: Session[] = [];
      for (const [i, { names }] of repos.entries()) {
        const session = await Session.open(bin[arm], copies[i] ?? '', environment(home, run.mark));
        sessions.push(session);
        const ask = () => session.call(...question(arm, 'explore', names[0] ?? ''));
        while (unfinished((await ask()).text)) await Bun.sleep(1000);
        await Bun.sleep(SETTLE_MS);
        read(i + 1, false);
      }
      if (round === 1) {
        await Bun.sleep(IDLE_MS);
        read(repos.length, true);
      }
      if (!fromNothing)
        for (const [i, { dir, names }] of repos.entries())
          for (const name of names)
            for (const kind of KINDS) {
              const reply = await sessions[i]?.call(...question(arm, kind, name));
              if (!reply) throw new Error(`no session in ${dir}`);
              const answered = answers(arm, reply.text);
              timed.push({ arm, round, repo: dir, kind, name, ms: reply.ms, answered });
            }
    }

  const versions = { ulsp: versionOf(bin.ulsp), codegraph: versionOf(bin.codegraph) };
  if (values['--json'])
    writeFileSync(
      values['--json'],
      `${JSON.stringify({ started, rounds, fromNothing, versions, readings, timed }, null, 1)}\n`,
    );
  const memory = (arm: Arm, open: number, idle: boolean) => {
    const of = readings.filter((r) => r.arm === arm && r.open === open && r.idle === idle);
    if (of.length === 0) return undefined;
    const mb = of.map((r) => r.bytes / MB);
    const [least, most] = [Math.min(...mb), Math.max(...mb)].map((n) => n.toFixed(0));
    return `${median(mb).toFixed(0)} MB (${least} to ${most}), ${median(of.map((r) => r.processes))} processes`;
  };
  const steps = [...repos.map((_, i) => [i + 1, false] as const), [repos.length, true] as const];
  console.log(
    markdownTable(
      ['Projects open', 'Opened last', 'ulsp', 'CodeGraph'],
      steps.map(([open, idle]) => [
        ...[open, idle ? 'a minute without a question' : repos[open - 1]?.dir],
        ...[memory('ulsp', open, idle), memory('codegraph', open, idle)],
      ]),
    ),
  );
  const both = answeredByBoth(timed);
  const questions = (of: Timed[], kind: Kind) =>
    of.filter((t) => t.kind === kind && t.arm === 'ulsp' && t.round === 1).length;
  if (timed.length > 0)
    console.log(
      `\n${markdownTable(
        ['Question', 'Answered by both', 'ulsp', 'CodeGraph'],
        KINDS.map((kind) => [
          kind,
          `${questions(both, kind)} of ${questions(timed, kind)}`,
          ...(['ulsp', 'codegraph'] as const).map((arm) => {
            const ms = both.filter((t) => t.arm === arm && t.kind === kind).map((t) => t.ms);
            return `${median(ms).toFixed(1)} ms, one in twenty over ${percentile(ms, 95).toFixed(1)} ms`;
          }),
        ]),
      )}`,
    );
}
