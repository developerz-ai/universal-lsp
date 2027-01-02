/**
 * `bin/qa sweep --against <version|binary> [project...] [--symbols N]`: the same renames by the last
 * release and by this build, applied to copies of the large projects of tests/corpus/big.json, and each
 * line that only one of the two wrote.
 *
 * Before 1.7 it found in an hour what 15,000 tests had not: names that could no longer be renamed at all,
 * uses that a fix had lost, and edits that depended on how much time was left. A test has the spellings
 * that its author thought of. Which of the two is right a person reads, or the project's compiler says:
 * a line that is gone may be a use lost or a mistake mended. So a difference is no failure. What fails is
 * an answer that does not come, one that says other than what stands on the disk, and a project where not
 * one rename was written by both: it compared nothing.
 *
 * Nothing is written to a clone, and nothing of a project is run. DEV-TIME ONLY: docs/engine/qa.md.
 */
import { mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { fail, ok, step } from '../lib/log.ts';
import { BIG_LIST, type BigProject, clone, parseProjects } from './big.ts';
import { linesOf } from './big-lost.ts';
import { settle } from './daemon-soak/agents.ts';
import { intFlag, parseArgs } from './lib/args.ts';
import { olderUlsp } from './lib/older.ts';
import { reportDir, Scratch, ulspBin, writeReport } from './lib/paths.ts';
import { QaError } from './lib/stats.ts';
import { markdownTable } from './lib/table.ts';
import { McpClient } from './mcp/client.ts';
import { resultOf, textOf } from './mcp/shapes.ts';
import { handleAt } from './renames.ts';
import { ProjectCopy } from './sweep-copy.ts';

/** An answer has eight seconds of its own, and says so when that was not enough. */
const ANSWER_TIMEOUT_MS = 180_000;
const INDEX_TIMEOUT_MS = 15 * 60_000;
/** An answer that was cut goes on where it stopped. The widest one of 1.7 took five. */
const MOST_CALLS = 12;

const KINDS = new Set(
  'method function class interface field struct trait enum constant'.split(' '),
);
const USES = new Set('calls references extends implements instantiates'.split(' '));

export interface Subject {
  name: string;
  path: string;
  line: number;
  kind: string;
  uses: number;
}

/** The last part of a name, `add` of `DisposableStore.add`. */
const shortName = (name: string) => name.split(/::|[.#\\]/).at(-1) ?? '';

/**
 * The `n` symbols with the most certain uses in `ulsp export --jsonl <file>`, which has all nodes
 * before the first edge: one of each name, and no more than a third of one kind.
 */
export async function mostUsed(file: string, n: number): Promise<Subject[]> {
  const nodes: Subject[] = [];
  for await (const line of linesOf(file)) {
    const row = JSON.parse(line);
    if (row.type === 'node')
      nodes[row.id] = { name: row.name, path: row.path, line: row.line, kind: row.kind, uses: 0 };
    else if (row.certain && USES.has(row.kind)) {
      const used = nodes[row.to];
      if (used) used.uses += 1;
    }
  }
  const out: Subject[] = [];
  const names = new Set<string>();
  const most = Math.max(2, Math.floor(n / 3));
  for (const node of nodes.sort((a, b) => b.uses - a.uses)) {
    if (out.length === n || node.uses === 0) break;
    if (!KINDS.has(node.kind) || !/^[A-Za-z_]\w*$/.test(shortName(node.name))) continue;
    if (names.has(node.name) || out.filter(({ kind }) => kind === node.kind).length >= most)
      continue;
    names.add(node.name);
    out.push(node);
  }
  return out;
}

/** Written as the old one is: a capital is public in Go, and a `_` private in Dart. */
export function newNameOf(name: string): string {
  const [, under = '', rest = ''] = /^(_*)(.*)$/.exec(shortName(name)) ?? [];
  if (/^[A-Z][A-Z0-9_]+$/.test(rest)) return `${under}ZORKLE`;
  return `${under}${/^[A-Z]/.test(rest) ? 'Zorkle' : 'zorkle'}`;
}

/** Whether an answer stopped for the time, and the same call goes on. */
export const unfinished = (text: string): boolean =>
  /ask again(?! (?:with its handle|changes nothing))|goes on from (?:here|there)/.test(text);

const summaryOf = (text: string) => /^summary: (.*)$/m.exec(text)?.[1] ?? text.slice(0, 200);

/** What one build did with one rename. */
export interface Outcome {
  /** `path:line` of each line it wrote, with its text; null where it wrote nothing. */
  wrote: Map<string, string> | null;
  files: number;
  summary: string;
  calls: number;
  ms: number;
  /** Where what it says is not what it did. */
  defect?: string;
}

/** The rename of `subject` in `copy`, applied for real, and taken back again. */
async function rename(c: McpClient, copy: ProjectCopy, subject: Subject): Promise<Outcome> {
  const started = performance.now();
  const new_name = newNameOf(subject.name);
  let handle = `${subject.path}:${subject.name}`;
  let calls = 0;
  const ask = async (apply: boolean): Promise<string> => {
    for (;;) {
      const named = { handle, new_name, allow_heuristic: true, ...(apply && { apply }) };
      const params = { name: 'rename', arguments: named };
      const { msg } = await c.request('tools/call', params, ANSWER_TIMEOUT_MS);
      c.received.length = 0;
      calls += 1;
      const text = textOf(resultOf(msg));
      if (text === '')
        throw new QaError(
          `rename ${handle}: ${c.open ? `no answer in ${ANSWER_TIMEOUT_MS / 1000} s` : 'the server ended'}\n${c.stderr}`,
        );
      const its = handleAt(text, subject);
      if (its !== undefined && its !== handle) handle = its;
      else if (!unfinished(text) || calls >= MOST_CALLS) return text;
      else await settled(c);
    }
  };
  // Previewed first, as an agent does: what is refused there is not tried.
  let text = await ask(false);
  const applies = /^status: preview$/m.test(text) && !summaryOf(text).includes('apply is refused');
  if (applies) text = await ask(true);
  const applied = /^status: applied$/m.test(text);
  const { files, lines, otherwise } = copy.written();
  copy.restore(files);
  if (files.length > 0) await settled(c);

  const claimed = Number(
    / edits? in ([\d,]+) files?\b/.exec(summaryOf(text))?.[1]?.replace(/,/g, ''),
  );
  const defect =
    otherwise.length > 0
      ? `a rename changed more than lines: ${otherwise.slice(0, 5).join(', ')}`
      : !applied && files.length > 0
        ? `it says that nothing was written, and ${files.length} files were: ${files.slice(0, 5).join(', ')}`
        : applied && claimed !== files.length
          ? `it says that it wrote ${claimed} files, and ${files.length} are changed`
          : undefined;
  return {
    wrote: applied ? lines : null,
    files: files.length,
    summary: summaryOf(text),
    calls,
    ms: performance.now() - started,
    ...(defect !== undefined && { defect }),
  };
}

async function settled(c: McpClient): Promise<void> {
  const { ms, last } = await settle(c, INDEX_TIMEOUT_MS);
  if (ms === null) throw new QaError(`the index is not settled: ${last}\n${c.stderr}`);
}

/** One build on a copy of its own of one project: `what` it renames, or how many of the most used. */
async function sweepWith(
  bin: string,
  source: string,
  what: readonly Subject[] | number,
): Promise<{ subjects: readonly Subject[]; outcomes: Outcome[] }> {
  using scratch = new Scratch('sweep');
  const copy = await ProjectCopy.of(source, join(scratch.dir, 'project'));
  const env = {
    HOME: scratch.dir,
    XDG_CACHE_HOME: scratch.cacheHome,
    XDG_STATE_HOME: scratch.dir,
    XDG_RUNTIME_DIR: scratch.dir,
    ULSP_NO_UPDATE_CHECK: '1',
  };
  const must = async (...args: string[]) => {
    const done = await run([bin, ...args], copy.root, { ...process.env, ...env });
    if (done.code !== 0)
      throw new QaError(`\`${bin} ${args.join(' ')}\` exited ${done.code}: ${done.stderr.trim()}`);
  };
  await must('init', '--no-marker');
  let subjects = what;
  if (typeof subjects === 'number') {
    const graph = join(scratch.dir, 'graph.jsonl');
    await must('export', '--jsonl', graph);
    subjects = await mostUsed(graph, subjects);
  }

  await using client = new McpClient([bin, 'serve', '--mcp', '--no-daemon'], copy.root, env);
  const clientInfo = { name: 'qa', version: '1' };
  const hello = { protocolVersion: '2025-06-18', capabilities: {}, clientInfo };
  await client.request('initialize', hello, INDEX_TIMEOUT_MS);
  client.notify('notifications/initialized');
  await settled(client);
  const outcomes: Outcome[] = [];
  for (const subject of subjects) outcomes.push(await rename(client, copy, subject));
  return { subjects, outcomes };
}

export interface Compared {
  subject: Subject;
  before: Outcome;
  now: Outcome;
}

/** Those of `a` that `b` did not write, or wrote otherwise: `path:line  text`. */
export const onlyIn = (a: Outcome, b: Outcome): string[] =>
  [...(a.wrote ?? [])]
    .filter(([place, text]) => b.wrote?.get(place) !== text)
    .map(([place, text]) => `${place}  ${text.slice(0, 200)}`);

const both = ({ before, now }: Compared) => before.wrote !== null && now.wrote !== null;
const differs = (each: Compared) =>
  both(each)
    ? onlyIn(each.before, each.now).length + onlyIn(each.now, each.before).length > 0
    : each.before.wrote !== each.now.wrote;

/** What a person has to read of one project: each rename that the two did not do alike. */
export function differences(all: readonly Compared[], versions: readonly [string, string]): string {
  const said = ({ wrote, files, summary }: Outcome, version: string) =>
    wrote === null
      ? `  ${version} writes nothing: ${summary}\n`
      : `  ${version} writes ${wrote.size} lines in ${files} files\n`;
  return all
    .filter(differs)
    .map((each) => {
      const { subject, before, now } = each;
      const lists = both(each)
        ? [onlyIn(before, now), onlyIn(now, before)].map((lines, i) =>
            lines.length === 0
              ? ''
              : `  only ${versions[i]}, ${lines.length}:\n${lines.map((line) => `    ${line}\n`).join('')}`,
          )
        : [];
      return (
        `${subject.path}:${subject.name} (${subject.kind}, ${subject.uses} uses) → ${newNameOf(subject.name)}\n` +
        said(before, versions[0]) +
        said(now, versions[1]) +
        lists.join('')
      );
    })
    .join('\n');
}

/** What fails the run, of one project. */
export function defectsOf(project: string, all: readonly Compared[]): string[] {
  const out = all.flatMap(({ subject, before, now }) =>
    [before.defect && `the older one: ${before.defect}`, now.defect]
      .filter((each) => each !== undefined && each !== '')
      .map((each) => `${project} ${subject.path}:${subject.name}: ${each}`),
  );
  if (!all.some(both))
    out.push(
      `${project}: none of ${all.length} renames was written by both, so nothing is compared. ` +
        `The last answer: ${all.at(-1)?.now.summary ?? 'no symbol with a certain use'}`,
    );
  return out;
}

export function report(
  projects: ReadonlyMap<string, readonly Compared[]>,
  versions: readonly [string, string],
): string {
  const count = (all: readonly Compared[], a: 'before' | 'now', b: 'before' | 'now') =>
    all.filter(both).reduce((sum, each) => sum + onlyIn(each[a], each[b]).length, 0);
  const seconds = (all: readonly Compared[], of: 'before' | 'now') =>
    Math.round(all.reduce((sum, each) => sum + each[of].ms, 0) / 1000);
  return markdownTable(
    [
      ...['project', 'renames', 'written by both'],
      ...versions.map((version) => `only ${version} can`),
      ...versions.map((version) => `lines only ${version} wrote`),
      'seconds',
    ],
    [...projects].map(([name, all]) => [
      name,
      all.length,
      all.filter(both).length,
      all.filter((each) => each.before.wrote !== null && each.now.wrote === null).length,
      all.filter((each) => each.before.wrote === null && each.now.wrote !== null).length,
      count(all, 'before', 'now'),
      count(all, 'now', 'before'),
      `${seconds(all, 'before')} → ${seconds(all, 'now')}`,
    ]),
  );
}

/** The same renames by both, the newer one first: its index says what is used most. */
export async function sweepProject(
  source: string,
  binaries: { before: string; now: string },
  symbols: number,
): Promise<Compared[]> {
  const now = await sweepWith(binaries.now, source, symbols);
  const before = await sweepWith(binaries.before, source, now.subjects);
  return now.subjects.map((subject, i) => ({
    subject,
    before: before.outcomes[i] as Outcome,
    now: now.outcomes[i] as Outcome,
  }));
}

const versionOf = async (bin: string) => (await run([bin, '--version'])).stdout.trim();

export async function sweepMain(argv: string[]): Promise<number> {
  const args = parseArgs(argv, ['--against', '--symbols']);
  const symbols = intFlag(args, '--symbols', 10);
  const against = args.values['--against'];
  if (against === undefined)
    throw new QaError('bin/qa sweep needs --against <the last release, or a binary of it>');
  const all = parseProjects(await Bun.file(join(REPO_ROOT, BIG_LIST)).json());
  const unknown = args.positional.filter((name) => !all.some((p) => p.name === name));
  if (unknown.length > 0)
    throw new QaError(`no project ${unknown.join(', ')} (${all.map((p) => p.name).join(' ')})`);
  const chosen: BigProject[] = all.filter(
    ({ name }) => args.positional.length === 0 || args.positional.includes(name),
  );

  using scratch = new Scratch('sweep-older');
  const binaries = { before: await olderUlsp(against, scratch.dir), now: ulspBin() };
  if (readFileSync(binaries.before).equals(readFileSync(binaries.now)))
    throw new QaError(
      `${binaries.before} and ${binaries.now} are one binary, and every line would be alike. ` +
        'Fix: ULSP_BIN=<the build to look at>',
    );
  const [was, is] = [await versionOf(binaries.before), await versionOf(binaries.now)];
  const versions = [was, is === was ? `${is}, this build` : is] as const;

  const dir = join(reportDir(new Date()), 'sweep');
  rmSync(dir, { recursive: true, force: true }); // or a project of an earlier run passes for this one's
  mkdirSync(dir, { recursive: true });
  const done = new Map<string, Compared[]>();
  const defects: string[] = [];
  for (const project of chosen) {
    step(`${project.name}: ${symbols} renames by ${versions.join(' and by ')}`);
    try {
      const compared = await sweepProject(await clone(project), binaries, symbols);
      done.set(project.name, compared);
      defects.push(...defectsOf(project.name, compared));
      writeFileSync(join(dir, `${project.name}.txt`), differences(compared, versions));
    } catch (error) {
      // One that ends the server is the finding, and the other projects have theirs.
      if (!(error instanceof QaError)) throw error;
      defects.push(`${project.name}: ${error.message}`);
    }
    // After each: what stops the run half way takes nothing of an hour's work along.
    writeFileSync(join(dir, 'sweep.md'), `${report(done, versions)}\n`);
    writeReport(
      join(dir, 'sweep.json'),
      [...done].map(([name, compared]) => ({
        project: name,
        renames: compared.map(({ subject, before, now }) => ({
          subject,
          before: { ...before, wrote: before.wrote?.size ?? null },
          now: { ...now, wrote: now.wrote?.size ?? null },
        })),
      })),
    );
  }
  console.log(`\n${report(done, versions)}\n`);
  for (const each of defects) fail(each);
  const read = [...done.values()].flat().filter(differs).length;
  if (defects.length > 0) return 1;
  ok(
    read === 0
      ? `${done.size} projects: the two write the same lines`
      : `${done.size} projects, ${read} renames to read: which of the two is right? ${dir}`,
  );
  return 0;
}
