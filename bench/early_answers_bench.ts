// How many questions ulsp answers before CodeGraph's first answer, from no index at all
// (docs/engine/compared-with-codegraph.md).
//
//   bun run bench/early_answers_bench.ts <checkout of Gin> --ulsp <ulsp> --codegraph <codegraph> \
//       [--rounds 5] [--json <out.json>] [--list <out.tsv>]
//
// Every round times CodeGraph first: `codegraph init`, then one question in a new process. Then
// ulsp starts from nothing too, answers that same question the same way, opens one agent's session
// and answers one question after another, never two at once. What counts is what arrived within
// CodeGraph's time of that round.
//
// The questions: every function the project defines exactly once, in alphabetical order, and four
// kinds in turn. No question comes twice. Only `status: ok` counts as an answer. "Nothing uses it"
// is one too; those are counted apart, and a text search says for how many the name stands
// elsewhere in the code.
import { spawnSync } from 'node:child_process';
import { realpathSync, writeFileSync } from 'node:fs';
import { loadavg } from 'node:os';
import { join } from 'node:path';

import { cli } from '../scripts/lib/cli.ts';
import { scratchDir } from '../scripts/lib/scratch.ts';
import { median } from '../scripts/qa/lib/stats.ts';
import { markdownTable } from '../scripts/qa/lib/table.ts';
import { copyProject, envFor, freshHome, startRun } from './apart.ts';
import { type Arm, versionOf } from './codegraph_bench.ts';
import { definedOnce, readCode, readSources } from './questions.ts';
import { Session } from './session.ts';

/** The question both tools answer first, as in codegraph_bench.ts. */
const FIRST = 'SetMode';
const KINDS = ['where is it', 'show it', 'what calls it', 'what breaks if it changes'] as const;
type Kind = (typeof KINDS)[number];

/** The question at place `i`: all names once, then all again with the next kind. */
export function questionAt(names: readonly string[], i: number): { kind: Kind; name: string } {
  const place = i % names.length;
  const name = names[place];
  const kind = KINDS[(place + Math.floor(i / names.length)) % KINDS.length];
  if (!name || !kind || i >= names.length * KINDS.length) throw new Error('no question is left');
  return { kind, name };
}
const ASK: Record<Kind, (name: string) => [tool: string, args: object]> = {
  'where is it': (name) => ['search', { query: name }],
  'show it': (name) => ['symbol', { handle: name }],
  'what calls it': (name) => [
    'relations',
    { handle: name, direction: 'callers', allow_heuristic: true },
  ],
  'what breaks if it changes': (name) => ['impact', { handles: [name] }],
};

/** What an answer says in its summary, or undefined for a reply that is no answer. */
export function summaryOf(text: string): string | undefined {
  if (!text.startsWith('status: ok\n')) return undefined;
  return /^summary: (.*)$/m.exec(text)?.[1];
}
/** An answer that found nothing. */
export const nothing = (summary: string) =>
  /^0 (?:matches|symbols?|callers)\b|→ 0 dependents\b/.test(summary);

/** How often the code says a name, its definition aside. */
export function saidElsewhere(sources: ReadonlyMap<string, string>, name: string): number {
  const word = new RegExp(`\\b${name}\\b`, 'g');
  let times = 0;
  for (const [path, text] of sources) times += readCode(text, path).code.match(word)?.length ?? 0;
  return times - 1;
}

interface Answer {
  at: number;
  ms: number;
  kind: Kind;
  name: string;
  summary: string;
}

if (import.meta.main) {
  const { args, values } = cli({
    usage:
      'bun run bench/early_answers_bench.ts <checkout of Gin> --ulsp <ulsp> ' +
      '--codegraph <codegraph> [--rounds 5] [--json <out.json>] [--list <out.tsv>]',
    about: "Counts what ulsp answers before CodeGraph's first answer.",
    valued: ['--ulsp', '--codegraph', '--rounds', '--json', '--list'],
    args: [1, 1],
  });
  const bin = { ulsp: values['--ulsp'] ?? 'ulsp', codegraph: values['--codegraph'] ?? 'codegraph' };
  const from = realpathSync(args[0] ?? '');
  const sources = readSources(from, /\.go$/);
  const names = [...definedOnce(sources).keys()];

  /** A fresh copy and home, `init`, and the first question in a new process. */
  const fromNothing = (arm: Arm, dir: string, mark: string) => {
    const cwd = copyProject(from, join(dir, 'project'));
    const env = envFor(freshHome(join(dir, 'home')), mark);
    const start = performance.now();
    const steps =
      arm === 'ulsp'
        ? [['init'], ['relations', FIRST, '--allow-heuristic', '--limit', '1000', '--json']]
        : [
            ['init', '--yes'],
            ['callers', FIRST, '--limit', '1000', '--json'],
          ];
    for (const argv of steps) {
      const r = spawnSync(bin[arm], argv, { cwd, env, encoding: 'utf8', maxBuffer: 1 << 28 });
      if (r.status !== 0) throw new Error(`${arm} ${argv.join(' ')}: ${r.stderr || r.stdout}`);
    }
    return { cwd, env, start, first: performance.now() - start };
  };

  const rounds = [];
  for (let round = 1; round <= Number(values['--rounds'] ?? 5); round++) {
    const load = loadavg()[0] ?? 0;
    const time = (() => {
      using scratch = scratchDir('early-answers-');
      using run = startRun();
      return fromNothing('codegraph', scratch.dir, run.mark).first;
    })();
    using scratch = scratchDir('early-answers-');
    using run = startRun();
    const { cwd, env, start, first } = fromNothing('ulsp', scratch.dir, run.mark);
    const session = await Session.open(bin.ulsp, cwd, env);
    const answers: Answer[] = [];
    let refused = 0;
    for (let i = 0; ; i++) {
      const { kind, name } = questionAt(names, i);
      const { ms, text } = await session.call(...ASK[kind](name));
      const at = performance.now() - start;
      if (at > time) break;
      const summary = summaryOf(text);
      if (summary === undefined) refused++;
      else answers.push({ at, ms, kind, name, summary });
    }
    const count = answers.length + (first < time ? 1 : 0);
    rounds.push({ round, load, codegraph: time, first, count, refused, answers });
    console.error(`${round}: ${count} answers in ${(time / 1000).toFixed(2)} s`);
  }

  const counts = rounds.map((r) => r.count);
  const middle = rounds.find((r) => r.count === median(counts));
  if (!middle) throw new Error('no round');
  const empty = middle.answers.filter((a) => nothing(a.summary));
  const disputed = empty.filter((a) => saidElsewhere(sources, a.name) > 0);
  if (values['--json']) {
    const versions = { ulsp: versionOf(bin.ulsp), codegraph: versionOf(bin.codegraph) };
    const date = new Date().toISOString();
    writeFileSync(
      values['--json'],
      `${JSON.stringify({ date, versions, names: names.length, disputed, rounds }, null, 1)}\n`,
    );
  }
  if (values['--list'])
    writeFileSync(
      values['--list'],
      ['ms from the start\tquestion\tfunction\tanswer']
        .concat(`${middle.first.toFixed(0)}\twhat calls it\t${FIRST}\t(in a process of its own)`)
        .concat(middle.answers.map((a) => [a.at.toFixed(0), a.kind, a.name, a.summary].join('\t')))
        .join('\n')
        .concat('\n'),
    );
  const sec = (ms: number) => `${(ms / 1000).toFixed(2)} s`;
  console.log(
    markdownTable(
      ['Round', "CodeGraph's first answer", "ulsp's first answer", 'Answers by then', 'Refused'],
      rounds.map((r) => [r.round, sec(r.codegraph), sec(r.first), r.count, r.refused]),
    ),
  );
  console.log(
    `\nRound ${middle.round} is the middle one: ${middle.count} answers, ${empty.length} of them ` +
      `"nothing uses it". For ${disputed.length} of those the name stands elsewhere in the code: ` +
      `${disputed.map((a) => `${a.name} (${a.summary})`).join(', ') || 'none'}.\n`,
  );
  console.log(
    markdownTable(
      ['Question', 'Answers', 'Median'],
      KINDS.map((kind) => {
        const of = middle.answers.filter((a) => a.kind === kind).map((a) => a.ms);
        return [kind, of.length, `${median(of).toFixed(1)} ms`];
      }),
    ),
  );
}
