/**
 * `bin/qa renames <directory> --as typescript|python [--symbols N] [--seed S] [--against <version|ulsp>]`:
 * what a rename would write, judged by the project's SCIP index as `bin/qa callers` is. Nothing is
 * applied: each symbol is renamed in a preview.
 *
 * A line is `wrong` where the rename writes the name and the index says that it is only of others
 * there; `silent` where the index has the symbol by its name and the rename neither writes the line
 * nor lists it as open; `needless` where it is listed as open and is the symbol's. The symbol's is
 * what has to keep one name with it, too: a method that it overrides, and what overrides that. A
 * rename that lists anything is refused until somebody has read those lines, so that needless ones
 * cost most.
 *
 * What the index does not know, a use through `any`, is no line here. With `--against` the same
 * symbols are asked of an older build, and those that only one of the two can apply are listed.
 * DEV-TIME ONLY.
 */
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { ok, step } from '../lib/log.ts';
import { type As, indexed } from './callers.ts';
import { intFlag, parseArgs } from './lib/args.ts';
import { olderUlsp } from './lib/older.ts';
import { reportDir, Scratch, ulspBin, writeReport } from './lib/paths.ts';
import { fnv1a, QaError } from './lib/stats.ts';
import { markdownTable } from './lib/table.ts';
import { lineStarts, tsNames } from './lib/ts-names.ts';
import { ulsp } from './lib/ulsp.ts';
import { McpClient } from './mcp/client.ts';
import { resultOf, textOf } from './mcp/shapes.ts';
import type { ScipIndex } from './scip-decode.ts';
import { symbolKind } from './scip-score.ts';

const DEFINITION = 0x1;
const OBJECT_KEY = /\d+:$/;
const TIMEOUT_MS = 10 * 60_000;

export interface Subject {
  name: string;
  path: string;
  /** Of its definition, from 1. */
  line: number;
  symbol: string;
  /** `path:line` where the index has it, or one of its family, by its name. */
  own: Set<string>;
}

/**
 * Whose names stand where: `path:line` to name to symbols. Not what the index could not follow: an
 * import by an alias of an example's own config, `z.NEVER` through two modules that hand it on. It
 * has a symbol of that file alone there, which nothing defines. Nor the key of an object, `kind0:`:
 * it has one of its own at each object, and which type the object is written for is not said.
 */
export type Lines = Map<string, Map<string, Set<string>>>;

export function linesOf(idx: ScipIndex, source: ReadonlyMap<string, string>): Lines {
  const out: Lines = new Map();
  for (const { path, occurrences } of idx.documents) {
    const text = source.get(path) ?? '';
    const lines = text.split('\n');
    const starts = lineStarts(text);
    const { imported } = path.endsWith('.py') ? { imported: new Set() } : tsNames(path, text);
    const known = new Set(
      occurrences
        .filter(({ roles }) => roles & DEFINITION)
        .filter(({ line, end }) => !imported.has((starts[line] ?? 0) + (end ?? Number.NaN)))
        .map(({ symbol }) => symbol),
    );
    for (const { line, character, end, symbol } of occurrences) {
      if (lines[line] === undefined || end === null) continue;
      if (symbol.startsWith('local ') && !known.has(symbol)) continue;
      if (OBJECT_KEY.test(symbol)) continue;
      const key = `${path}:${line + 1}`;
      const names = out.get(key) ?? new Map<string, Set<string>>();
      const name = (lines[line] as string).slice(character, end);
      names.set(name, (names.get(name) ?? new Set()).add(symbol));
      out.set(key, names);
    }
  }
  return out;
}

/** What is defined once in the index, under a name that its file defines once. */
export function subjects(
  idx: ScipIndex,
  source: ReadonlyMap<string, string>,
  lines: Lines,
  family: (symbol: string) => string,
) {
  const defined = new Map<string, { name: string; path: string; line: number }[]>();
  for (const { path, occurrences } of idx.documents) {
    const text = (source.get(path) ?? '').split('\n');
    for (const { line, character, end, symbol, roles } of occurrences) {
      if (!(roles & DEFINITION) || end === null || symbol.startsWith('local ')) continue;
      const name = (text[line] ?? '').slice(character, end);
      defined.set(symbol, [...(defined.get(symbol) ?? []), { name, path, line: line + 1 }]);
    }
  }
  const names = new Map<string, number>();
  for (const { name, path } of [...defined.values()].flat())
    names.set(`${path}#${name}`, (names.get(`${path}#${name}`) ?? 0) + 1);
  const at = new Map<string, Set<string>>();
  const one = (symbol: string, name: string) => `${family(symbol)}#${name}`;
  for (const [key, all] of lines)
    for (const [name, symbols] of all)
      for (const symbol of symbols)
        at.set(one(symbol, name), (at.get(one(symbol, name)) ?? new Set()).add(key));
  const out: Subject[] = [];
  for (const [symbol, sites] of defined) {
    const [site] = sites;
    if (site === undefined || sites.length !== 1 || names.get(`${site.path}#${site.name}`) !== 1)
      continue;
    if (!['function', 'term', 'type'].includes(symbolKind(symbol))) continue;
    if (!/^[A-Za-z_]\w+$/.test(site.name) || /^(?:constructor|__\w+__)$/.test(site.name)) continue;
    out.push({ ...site, symbol, own: at.get(one(symbol, site.name)) ?? new Set() });
  }
  return out;
}

export interface Preview {
  /** Lines that the rename writes, and those that it lists as open. */
  written: Set<string>;
  open: Set<string>;
  /** Whether it can be applied as it is. */
  applies: boolean;
  /** Not all of the lines are in the answer. Where none is written, it plans nothing and says why. */
  cut: boolean;
  summary: string;
}

/**
 * How the lists of an answer begin whose lines somebody has to read first. The others tell what is
 * left as it is, and why: a string, what is proven to mean another. A line there was not renamed.
 */
export const OPEN = [
  'unexplained uses of the name',
  'candidate uses',
  "other definitions that may be this symbol's",
  'named there in another spelling',
  'used from another language as an accessor',
];

/** The answer of the `rename` tool: a unified diff, and the lines it does not know enough of. */
export function parsePreview(text: string): Preview {
  const out: Preview = {
    ...{ written: new Set(), open: new Set(), applies: false, cut: false },
    summary: /^summary: (.*)$/m.exec(text)?.[1] ?? '',
  };
  let path = '';
  let line = 0;
  let left = 0; // lines of the old text that the hunk still has
  let asks = false; // whether the list that is read is one of OPEN
  for (const each of text.split('\n')) {
    const hunk = /^@@ -(\d+)(?:,(\d+))? \+\d+(?:,\d+)? @@/.exec(each);
    if (hunk) {
      line = Number(hunk[1]);
      left = Number(hunk[2] ?? 1);
    } else if (left > 0 && /^[- ]/.test(each)) {
      if (each.startsWith('-')) out.written.add(`${path}:${line}`);
      line++;
      left--;
    } else if (left === 0 && each.startsWith('--- a/')) path = each.slice('--- a/'.length);
    else if (left === 0 && !each.startsWith('- '))
      asks = OPEN.some((title) => each.startsWith(title));
    else if (left === 0 && asks) {
      const open = /^- (\S.*?:\d+) {2}/.exec(each);
      if (open) out.open.add(open[1] as string);
      out.cut ||= /^- \+\d+ more$/.test(each);
    }
  }
  out.cut ||= /^\[truncated: /m.test(text);
  out.applies = /^status: preview$/m.test(text) && !out.summary.includes('apply is refused');
  return out;
}

export interface Judged {
  wrong: string[];
  silent: string[];
  needless: string[];
}

/**
 * What keeps one name: a class and its constructor, which `new Till()` is said to be, and whatever
 * overrides or implements the same, by however many steps. Not a class and the one it extends, which
 * may have its name, nor two methods of one that nothing here defines, a library's: neither has to
 * change with the other. Nor what is `local 1` in the index: another file has one, too. What
 * `export { till } from './till'` hands on has a symbol of its own there, at the same place as the one
 * it is of.
 */
export function families(
  idx: ScipIndex,
  source: ReadonlyMap<string, string> = new Map(),
): (symbol: string) => string {
  const up = new Map<string, string>();
  const named = (symbol: string) => symbol.replace(/`<constructor>`\(\)\.$/, '');
  const member = (symbol: string) =>
    ['function', 'term'].includes(symbolKind(named(symbol))) && !symbol.startsWith('local ');
  const top = (symbol: string): string => {
    const its = named(symbol);
    let at = its;
    for (let next = up.get(at); next !== undefined; next = up.get(at)) at = next;
    if (at !== its) up.set(its, at);
    return at;
  };
  const join = (a: string, b: string) => {
    if (top(a) !== top(b)) up.set(top(a), top(b));
  };
  const defined = new Set(
    idx.documents.flatMap(({ occurrences }) =>
      occurrences.filter(({ roles }) => roles & DEFINITION).map(({ symbol }) => symbol),
    ),
  );
  for (const [symbol, others] of idx.implementations ?? [])
    for (const other of others) if (defined.has(other) && member(symbol)) join(symbol, other);
  for (const { path, occurrences } of idx.documents) {
    const text = source.get(path);
    if (text === undefined || path.endsWith('.py')) continue;
    const { exported } = tsNames(path, text);
    const starts = lineStarts(text);
    const first = new Map<number, string>(); // by the place where the name ends
    for (const { line, end, symbol } of occurrences) {
      const ends = (starts[line] ?? Number.NaN) + (end ?? Number.NaN);
      if (!exported.has(ends) || symbol.startsWith('local ')) continue;
      join(first.get(ends) ?? symbol, symbol);
      first.set(ends, symbol);
    }
  }
  return top;
}

export function judge({ name, own }: Subject, preview: Preview, lines: Lines): Judged {
  const known = (key: string) => preview.written.has(key) || preview.open.has(key);
  return {
    // Where the index has nothing of the name it says nothing against the line.
    wrong: [...preview.written].filter((key) => lines.get(key)?.has(name) && !own.has(key)),
    silent: preview.cut || preview.written.size === 0 ? [] : [...own].filter((key) => !known(key)),
    needless: [...preview.open].filter((key) => own.has(key)),
  };
}

/** Its handle, where the answer lists several definitions that were named and asks for one. */
export function handleAt(
  text: string,
  { path, line }: Pick<Subject, 'path' | 'line'>,
): string | undefined {
  const its = `(${path}:${line}) #`;
  const listed = text.split('\n').find((each) => each.startsWith('- ') && each.includes(its));
  return listed && /\) (#\w+)/.exec(listed)?.[1];
}

type Asked = { subject: Subject; preview: Preview; judged: Judged }[];

async function ask(bin: string, root: string, cacheHome: string, all: readonly Subject[]) {
  const ctx = { bin, root, cacheHome, scratch: root, timeoutMs: TIMEOUT_MS };
  const { problem } = await ulsp(ctx, 'init', ['--no-marker']);
  if (problem) throw new QaError(`ulsp init: ${problem}`);
  const env = { XDG_CACHE_HOME: cacheHome };
  await using client = new McpClient([bin, 'serve', '--mcp', '--no-daemon'], root, env);
  const clientInfo = { name: 'qa', version: '1' };
  const hello = { protocolVersion: '2025-06-18', capabilities: {}, clientInfo };
  await client.request('initialize', hello, TIMEOUT_MS);
  client.notify('notifications/initialized');
  const out: { subject: Subject; preview: Preview }[] = [];
  for (const subject of all) {
    const rename = async (handle: string) => {
      const params = { name: 'rename', arguments: { handle, new_name: `zz${subject.name}` } };
      const { msg } = await client.request('tools/call', params, TIMEOUT_MS);
      const text = textOf(resultOf(msg));
      if (text === '') throw new QaError(`rename ${handle}: no answer\n${client.stderr}`);
      return text;
    };
    const first = await rename(`${subject.path}:${subject.name}`);
    const other = handleAt(first, subject);
    out.push({ subject, preview: parsePreview(other ? await rename(other) : first) });
  }
  return out;
}

export async function renamesMain(argv: string[]): Promise<number> {
  const p = parseArgs(argv, ['--as', '--symbols', '--seed', '--against']);
  const n = intFlag(p, '--symbols', 300);
  const seed = intFlag(p, '--seed', 1);
  const [directory] = p.positional;
  if (!directory)
    throw new QaError(
      'usage: bin/qa renames <directory> --as typescript|python [--symbols N] [--seed S] [--against <version|ulsp>]',
    );
  using scratch = new Scratch('renames');
  const { name, root, index, text } = await indexed(
    directory,
    p.values['--as'] as As,
    scratch.dir,
    ['ulsp'],
  );
  const lines = linesOf(index, text);
  const all = subjects(index, text, lines, families(index, text));
  const order = (s: Subject) => fnv1a(`${seed} ${s.symbol}`);
  const drawn = all.sort((a, b) => order(a) - order(b)).slice(0, n);
  step(`${name}: ${all.length} symbols, ${drawn.length} drawn`);

  const against = p.values['--against'];
  const builds = [
    ulspBin(),
    ...(against ? [await olderUlsp(against, join(scratch.dir, 'older'))] : []),
  ];
  const answers: Asked[] = [];
  for (const [i, bin] of builds.entries()) {
    const said = await ask(bin, join(root, 'ulsp'), join(scratch.cacheHome, `${i}`), drawn);
    answers.push(said.map((a) => ({ ...a, judged: judge(a.subject, a.preview, lines) })));
  }
  const some = (asked: Asked, kind: keyof Judged) =>
    `${asked.filter(({ judged }) => judged[kind].length > 0).length} (${asked.reduce((sum, a) => sum + a.judged[kind].length, 0)} lines)`;
  const versions = await Promise.all(
    builds.map(async (bin) => (await run([bin, '--version'])).stdout.trim()),
  );
  console.log(
    `\n**${name}**: ${drawn.length} symbols, seed ${seed}\n\n` +
      markdownTable(
        [
          ...['', 'can be applied', 'plans nothing'],
          ...['writes a wrong line', 'says nothing of one', 'open without need'],
        ],
        answers.map((asked, i) => [
          `ulsp ${versions[i]}${i === 0 ? '' : ', against'}`,
          asked.filter(({ preview }) => preview.applies).length,
          asked.filter(({ preview }) => preview.written.size === 0).length,
          ...(['wrong', 'silent', 'needless'] as const).map((kind) => some(asked, kind)),
        ]),
      ),
  );
  const [now = [], before = []] = answers;
  const lost = now.filter((a, i) => !a.preview.applies && before[i]?.preview.applies);
  for (const { subject, preview } of lost)
    console.log(`only the older one applies ${subject.path}:${subject.name}: ${preview.summary}`);
  for (const { subject, judged } of now)
    for (const kind of ['wrong', 'silent', 'needless'] as const)
      if (judged[kind].length > 0)
        console.log(`${kind}: ${subject.path}:${subject.name} at ${judged[kind].join(' ')}`);
  const out = join(reportDir(new Date()), `renames-${name}.json`);
  writeReport(out, {
    versions,
    seed,
    answers: answers.map((asked) =>
      asked.map(({ subject, preview, judged }) => ({
        ...{ name: subject.name, path: subject.path, applies: preview.applies },
        ...{ summary: preview.summary, ...judged },
      })),
    ),
  });
  ok(`each symbol with its lines: ${out}`);
  return now.some(({ judged }) => judged.wrong.length > 0) ? 1 : 0;
}
