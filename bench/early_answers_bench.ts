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
import { codeOnly } from './code_only.ts';
import { type Arm, filesOf, indexed, versionOf } from './codegraph_bench.ts';
import { definedOnce, readSources } from './questions.ts';
import { Session } from './session.ts';

/** The question both tools answer first, as in codegraph_bench.ts. */
const FIRST = 'SetMode';
const KINDS = ['where is it', 'show it', 'what calls it', 'what breaks if it changes'] as const;
type Kind = (typeof KINDS)[number];

/** Every question once: all names with one kind each, then all again with the next kind. */
export function* questionsFor(names: readonly string[]): Generator<{ kind: Kind; name: string }> {
  for (let pass = 0; pass < KINDS.length; pass++)
    for (const [place, name] of names.entries())
      yield { kind: KINDS[(place + pass) % KINDS.length] as Kind, name };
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

/** How often the code of Go files says each of these names, its definition aside. */
export function saidElsewhere(
  sources: ReadonlyMap<string, string>,
  names: readonly string[],
): Map<string, number> {
  const times = new Map(names.map((name) => [name, -1]));
  for (const [path, text] of sources)
    for (const [word] of codeOnly(text, path).matchAll(/\w+/g)) {
      const before = times.get(word);
      if (before !== undefined) times.set(word, before + 1);
    }
  return times;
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
  const once = definedOnce(sources);
  const names = [...once.keys()];
  const callers = [...(once.get(FIRST) ?? [])].sort();

  /**
   * A fresh copy and home, `init`, and the first question in a new process. The clock stops when
   * its answer is there; the answer has to be whole, or the time says nothing.
   */
  const fromNothing = (arm: Arm, dir: string, mark: string) => {
    const cwd = copyProject(from, join(dir, 'project'));
    const env = envFor(freshHome(join(dir, 'home')), mark);
    const start = performance.now();
    const tool = (...argv: string[]) => {
      const r = spawnSync(bin[arm], argv, { cwd, env, encoding: 'utf8', maxBuffer: 1 << 28 });
      if (r.status !== 0) throw new Error(`${arm} ${argv.join(' ')}: ${r.stderr || r.stdout}`);
      return r;
    };
    const init = arm === 'ulsp' ? tool('init') : tool('init', '--yes');
    const ask = arm === 'ulsp' ? ['relations', FIRST, '--allow-heuristic'] : ['callers', FIRST];
    const answer = tool(...ask, '--limit', '1000', '--json').stdout;
    const first = performance.now() - start;
    indexed(arm, `${init.stdout}${init.stderr}`);
    const { files } = filesOf(arm, answer);
    if (files.join() !== callers.join())
      throw new Error(`${arm} names ${files}, and the files that call ${FIRST} are ${callers}`);
    return { cwd, env, start, first };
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
    await using session = await Session.open(bin.ulsp, cwd, env);
    const answers: Answer[] = [];
    if (first < time) {
      const summary = `called from ${callers.length} files`;
      answers.push({ at: first, ms: first, kind: 'what calls it', name: FIRST, summary });
    }
    let refused = 0;
    for (const { kind, name } of questionsFor(names)) {
      if (name === FIRST && kind === 'what calls it') continue; // it was the first one
      const { ms, text } = await session.call(...ASK[kind](name));
      const at = performance.now() - start;
      if (at > time) break;
      const summary = summaryOf(text);
      if (summary === undefined) refused++;
      else answers.push({ at, ms, kind, name, summary });
    }
    const count = answers.length;
    rounds.push({ round, load, codegraph: time, first, count, refused, answers });
    console.error(`${round}: ${count} answers in ${(time / 1000).toFixed(2)} s`);
  }

  const counts = rounds.map((r) => r.count);
  const middle = rounds.find((r) => r.count === median(counts));
  if (!middle) throw new Error('no round');
  const session = middle.answers.filter((a) => a.at !== middle.first);
  const empty = middle.answers.filter((a) => nothing(a.summary));
  const elsewhere = saidElsewhere(
    sources,
    empty.map((a) => a.name),
  );
  const disputed = empty.filter((a) => (elsewhere.get(a.name) ?? 0) > 0);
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
        const of = session.filter((a) => a.kind === kind).map((a) => a.ms);
        return [kind, of.length, `${median(of).toFixed(1)} ms`];
      }),
    ),
  );
}
