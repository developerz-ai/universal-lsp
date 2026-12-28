/**
 * `bin/qa pull [project|directory...] [--commits N]` — the second day of an index. The old commit of
 * each project of tests/corpus/pulls.json is indexed; then two of the files that the newer one
 * changed come alone, one after the other, then all the rest, then the old commit is back. Each time
 * `ulsp sync` starts from what the last one saved. Then the same once more under one daemon
 * (pull-served.ts), and at last a blank line on top of every file, and none again, for which each is
 * read back from what was saved of it, whichever a pull happens to come by. Real history: what a
 * suite makes up has no file that nobody thought of (docs/engine/qa.md#a-pull).
 *
 * It fails where a saved index was not gone on from (`refusals`), and where one edge or symbol is
 * another than a fresh index of the same files has: at each of these stops, for what one of them
 * leaves wrong the next may put right. A directory is pulled from its `--commits`th first-parent
 * commit to HEAD, in a clone. The clones stay in the corpus cache; the work is done in a copy.
 */
import {
  cpSync,
  existsSync,
  lstatSync,
  mkdirSync,
  readFileSync,
  renameSync,
  rmSync,
  statSync,
  writeFileSync,
} from 'node:fs';
import { basename, dirname, join, resolve } from 'node:path';

import { run } from '../lib/cmd.ts';
import { fail, ok, step } from '../lib/log.ts';
import { intFlag, parseArgs } from './lib/args.ts';
import { corpusDir, REPO_ROOT, reportDir, Scratch, ulspBin, writeReport } from './lib/paths.ts';
import { QaError } from './lib/stats.ts';
import { markdownTable, ms } from './lib/table.ts';
import { at, type Ctx, num, ulsp } from './lib/ulsp.ts';
import {
  type Difference,
  differenceOf,
  type Graph,
  graphOf,
  Places,
  saysOtherwise,
} from './pull-edges.ts';
import { served } from './pull-served.ts';

export interface PullProject {
  name: string;
  url: string;
  from: string;
  to: string;
}

export const PULL_LIST = 'tests/corpus/pulls.json';
const TIMEOUT_MS = 15 * 60_000;

export function parsePulls(json: unknown): PullProject[] {
  const projects = (json as { projects?: PullProject[] }).projects ?? [];
  if (projects.length === 0) throw new QaError(`${PULL_LIST} has no project to pull`);
  for (const p of projects) {
    const right =
      /^[a-z][a-z-]*$/.test(p.name) &&
      /^https:\/\/github\.com\/[\w.-]+\/[\w.-]+$/.test(p.url) &&
      [p.from, p.to].every((commit) => /^[0-9a-f]{40}$/.test(commit)) &&
      p.from !== p.to;
    if (!right)
      throw new QaError(`${PULL_LIST}: '${p.name}' needs a name, a GitHub url and two commit ids`);
  }
  return projects;
}

/** Pure: the two files of `git diff --numstat -z` that changed most, those of code first. */
export function edited(numstat: string): string[] {
  const files = numstat.split('\0').flatMap((row) => {
    const [added, removed, path] = row.split('\t');
    return path && added !== '-' ? [{ path, lines: Number(added) + Number(removed) }] : [];
  });
  const code = (path: string) =>
    !/\.(md|txt|json|ya?ml|toml|lock|svg|rst)$|(^|\/)[^.]+$/i.test(path);
  return files
    .sort((a, b) => Number(code(b.path)) - Number(code(a.path)) || b.lines - a.lines)
    .slice(0, 2)
    .map(({ path }) => path);
}

interface Step {
  name: string;
  cpuMs: number | null;
  changed: number | null;
  /** Files whose references were looked up again; null of a release before 1.5. */
  resolved: number | null;
  problem: string | null;
}

export interface PullRun {
  project: string;
  files: number;
  /** Of them, or gone since: what differs between the two commits. */
  changed: number;
  /** What the changed files have of the bytes of all: they are not of the average size. */
  bytes: number;
  /** Files whose edges are others for the pull, of what the edits before it had left. */
  otherwise: number;
  edges: number;
  steps: Step[];
  /** Against a fresh index of the older commit with the first edit, and with both, before the pull. */
  edit: Difference;
  edits: Difference;
  /** Against a fresh index of the newer commit, and against the first index of the older one. */
  pulled: Difference;
  back: Difference;
  /** The pull again, taken in by a daemon. */
  served: Difference;
  /** Every file moved by a line, and put back. */
  shifted: Difference;
  every: Difference;
  /** Indexed, and not among those that moved: whether they can be read, nothing here says. */
  unread: number;
}

/** The stops at which the index is held to a fresh one, in their order, and what each is called. */
const HELD = [
  ['first edit', 'edit'],
  ['edits', 'edits'],
  ['pull', 'pulled'],
  ['back', 'back'],
  ['served', 'served'],
  ['every file moved', 'shifted'],
  ['every file', 'every'],
] as const;

/** A sync that has nothing to take in: what the one before it, or the daemon, missed is here. */
const AGAIN = new Set(['again', 'after the daemon']);
/** Those that take in what was pulled. */
const TAKES_IN = new Set(['edit', 'next edit', 'pull']);

/** Pure: what is wrong with one run, a line each. */
export function defectsOf(r: PullRun): string[] {
  const out = r.steps.flatMap((s) => (s.problem === null ? [] : [`${s.name}: ${s.problem}`]));
  for (const { name, changed, problem } of r.steps)
    if (AGAIN.has(name) && problem === null && changed !== 0)
      out.push(`${name}: ${changed ?? 'who knows how many'} files changed, and none did`);
  const news = r.steps.filter((s) => TAKES_IN.has(s.name));
  if (news.length > 0 && news.every((s) => s.changed === 0))
    out.push('pull: no file that is indexed changed');
  if (r.edges === 0) out.push('no edge was compared');
  if (r.unread > 0) out.push(`every file: ${r.unread} were not read`);
  for (const [name, key] of HELD) {
    const d = r[key];
    const n = d.stale.length + d.missing.length;
    if (n > 0)
      out.push(
        `${name}: ${d.stale.length} stale and ${d.missing.length} missing, such as ` +
          `${d.stale[0] ?? d.missing[0]}`,
      );
  }
  return out.map((what) => `${r.project} ${what}`);
}

/**
 * Pure: a row each. What a step costs is a share of the first index of the same run, whatever the
 * machine; that of a pull is for reading beside what it changed: in bytes, not files.
 */
export function pullReport(runs: PullRun[]): string {
  const at = (r: PullRun, name: string) => r.steps.find((s) => s.name === name);
  const cost = (r: PullRun, name: string) => {
    const [cpu, whole] = [at(r, name)?.cpuMs, at(r, 'init')?.cpuMs];
    return cpu && whole ? `${ms(cpu)}, ${((100 * cpu) / whole).toFixed(1)}%` : null;
  };
  return markdownTable(
    [
      ...['project', 'files', 'changed', 'edges', 'init', 'one edit', 'the next', 'pull', 'back'],
      ...['bytes changed', 'resolved', 'had to', 'differ'],
    ],
    runs.map((r) => [
      ...[r.project, r.files, r.changed, r.edges],
      ms(at(r, 'init')?.cpuMs),
      ...['edit', 'next edit', 'pull', 'back'].map((name) => cost(r, name)),
      `${Math.round(100 * r.bytes)}%`,
      at(r, 'pull')?.resolved,
      r.otherwise,
      HELD.reduce((n, [, key]) => n + r[key].stale.length + r[key].missing.length, 0),
    ]),
  );
}

const bytesOf = (root: string, paths: Iterable<string>): number =>
  [...paths].reduce((sum, path) => sum + statSync(join(root, path)).size, 0);

/** A blank line on top of each of these files; a link and what is not text stay. How many moved. */
function shift(root: string, paths: Iterable<string>): number {
  let moved = 0;
  for (const path of paths) {
    const file = join(root, path);
    if (!lstatSync(file).isFile()) continue;
    const bytes = readFileSync(file);
    if (bytes.subarray(0, 8000).includes(0)) continue;
    writeFileSync(file, Buffer.concat([NEWLINE, bytes]));
    moved++;
  }
  return moved;
}
const NEWLINE = Buffer.from('\n');

async function git(root: string, ...args: string[]): Promise<string> {
  const res = await run(['git', '-C', root, ...args]);
  if (res.code !== 0) throw new QaError(`git ${args.join(' ')} in ${root}: ${res.stderr.trim()}`);
  return res.stdout;
}

/** The two commits of `p` and no other, kept in the corpus cache. */
async function fetched(p: PullProject): Promise<string> {
  const pair = [p.from, p.to].map((commit) => commit.slice(0, 12)).join('-');
  const dir = join(corpusDir(), 'pull', `${p.name}-${pair}`);
  if (existsSync(dir)) return dir;
  step(`${p.name}: fetching ${pair}`);
  const part = `${dir}.part-${process.pid}`; // whole, or not there
  mkdirSync(part, { recursive: true });
  try {
    await git(part, 'init', '--quiet');
    await git(part, 'fetch', '--quiet', '--depth', '1', p.url, p.from, p.to);
    renameSync(part, dir);
  } finally {
    rmSync(part, { recursive: true, force: true });
  }
  return dir;
}

/** `dir`, from its first-parent commit `commits` back, or its first one. */
export async function local(dir: string, commits: number): Promise<PullProject> {
  const log = await git(dir, 'rev-list', '--first-parent', '-n', String(commits + 1), 'HEAD');
  const ids = log.trim().split('\n');
  const [to, from] = [ids[0] as string, ids.at(-1) as string];
  if (from === to) throw new QaError(`${dir} has one commit: there is nothing to pull`);
  return { name: basename(dir), url: dir, from, to };
}

/** One project from the older commit to the newer one, and back. `daemon` takes the pull in once more. */
export async function pullOne(p: PullProject, out: string, daemon = served): Promise<PullRun> {
  using scratch = new Scratch(`pull-${p.name}`);
  const root = join(scratch.dir, 'repo');
  if (p.url.startsWith('https:')) cpSync(await fetched(p), root, { recursive: true });
  else await git(dirname(root), 'clone', '--quiet', '--no-hardlinks', '--no-checkout', p.url, root);
  const checkout = (commit: string) => git(root, 'checkout', '--quiet', '--force', commit);
  await checkout(p.from);

  const bin = ulspBin();
  const ctx = (cache: string): Ctx => ({
    ...{ bin, root, scratch: scratch.dir, timeoutMs: TIMEOUT_MS },
    cacheHome: join(scratch.cacheHome, cache),
  });
  const kept = ctx('kept');
  mkdirSync(kept.cacheHome);
  const steps: Step[] = [];
  const index = async (name: string, verb: 'init' | 'sync', where = kept) => {
    const { timed, envelope, problem } = await ulsp(where, verb, ['--no-marker']);
    const changed = num(at(envelope?.data, 'changed'));
    const resolved = num(at(envelope?.data, 'resolved'));
    steps.push({ name, cpuMs: timed.cpuMs, changed, resolved, problem });
    return changed ?? 0;
  };
  const places = new Places();
  const graph = async (where: Ctx): Promise<Graph> => {
    const file = join(scratch.dir, 'graph.jsonl');
    const { problem } = await ulsp(where, 'export', [file, '--jsonl']);
    if (problem) throw new QaError(`${p.name}: export: ${problem}`);
    const read = await graphOf(file, places);
    rmSync(file); // `export` writes over nothing
    return read;
  };
  /** What an index has that never saw these files otherwise than they are now. */
  const fresh = async (name: string): Promise<Graph> => {
    const where = ctx(name);
    mkdirSync(where.cacheHome);
    await index(name, 'init', where);
    return graph(where);
  };

  step(`${p.name}: ${bin}`);
  await index('init', 'init');
  const before = await graph(kept);
  const range = [p.from, p.to] as const;
  const modified = await git(root, 'diff', '--numstat', '-z', '--diff-filter=M', ...range);
  const edits = edited(modified).map(
    (path) => () => git(root, 'checkout', '--quiet', p.to, '--', path),
  );
  let start = before;
  const mixed: Difference[] = [];
  for (const [i, edit] of edits.entries()) {
    await edit();
    await index(i === 0 ? 'edit' : 'next edit', 'sync');
    start = await graph(kept); // each time: the next sync may put right what this one missed
    mixed.push(differenceOf(start, await fresh(`fresh-edit-${i}`), places));
  }
  const none = { stale: [], missing: [] };
  const [edit = none, both = none] = mixed; // of one edit alone the first stop says it
  await checkout(p.to);
  await index('pull', 'sync');
  await index('again', 'sync');
  const synced = await graph(kept);
  const wanted = await fresh('fresh');
  const pulled = differenceOf(synced, wanted, places);
  await checkout(p.from);
  await index('back', 'sync');
  const back = differenceOf(await graph(kept), before, places);
  const problem = await daemon(kept, [...edits, () => checkout(p.to)]);
  steps.push({ name: 'served', cpuMs: null, changed: null, resolved: null, problem });
  await index('after the daemon', 'sync');
  const taken = differenceOf(await graph(kept), wanted, places);
  const size = bytesOf(root, wanted.files);
  const moved = shift(root, wanted.files);
  const unread = wanted.files.size - Math.min(moved, await index('every file', 'sync'));
  const shifted = differenceOf(await graph(kept), await fresh('fresh-shifted'), places);
  await checkout(p.to);
  await index('put back', 'sync');
  const every = differenceOf(await graph(kept), wanted, places);
  const held = { edit, edits: both, pulled, back, served: taken, shifted, every };
  for (const [name, d] of Object.entries(held)) {
    const lines = [...d.stale.map((e) => `stale   ${e}`), ...d.missing.map((e) => `missing ${e}`)];
    if (lines.length > 0)
      writeFileSync(join(out, `${p.name}-${name}.txt`), `${lines.join('\n')}\n`);
  }
  const listed = async (...args: string[]) =>
    (await git(root, ...args)).split('\0').filter(Boolean);
  const touched = new Set(await listed('diff', '--name-only', '-z', ...range));
  return {
    project: p.name,
    files: (await listed('ls-tree', '-r', '-z', '--name-only', p.to)).length,
    changed: touched.size,
    bytes:
      bytesOf(
        root,
        [...wanted.files].filter((path) => touched.has(path)),
      ) / size,
    otherwise: saysOtherwise(start, wanted),
    edges: [...synced.edges.values()].reduce((a, b) => a + b, 0),
    ...{ steps, ...held, unread },
  };
}

export async function pullMain(argv: string[]): Promise<number> {
  const args = parseArgs(argv, ['--commits']);
  const commits = intFlag(args, '--commits', 50);
  const all = parsePulls(await Bun.file(join(REPO_ROOT, PULL_LIST)).json());
  const chosen: PullProject[] = args.positional.length === 0 ? all : [];
  for (const spec of args.positional) {
    const known = all.find((p) => p.name === spec);
    const dir = resolve(spec);
    if (known) chosen.push(known);
    else if (existsSync(dir) && statSync(dir).isDirectory()) chosen.push(await local(dir, commits));
    else
      throw new QaError(
        `no project and no directory ${spec} (${all.map((p) => p.name).join(' ')})`,
      );
  }
  const dir = join(reportDir(new Date()), 'pull');
  mkdirSync(dir, { recursive: true });
  const runs: PullRun[] = [];
  for (const p of chosen) {
    runs.push(await pullOne(p, dir));
    // After each: what stops the run half way takes nothing of the others along.
    writeFileSync(join(dir, 'pull.md'), `${pullReport(runs)}\n`);
    writeReport(join(dir, 'pull.json'), runs);
  }
  console.log(`\n${pullReport(runs)}\n\nin whole: ${dir}`);
  const defects = runs.flatMap(defectsOf);
  for (const each of defects) fail(each);
  if (defects.length === 0) ok(`${runs.length} projects: every edge as a fresh index has it`);
  return defects.length === 0 ? 0 : 1;
}
