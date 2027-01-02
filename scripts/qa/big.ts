/**
 * `bin/qa big [project...] [--against <version|binary>]` — the large public projects of
 * tests/corpus/big.json, each at one commit: indexed cold, asked what an agent asks, and what
 * the answers say of the code held against the code. `--against` runs an older binary over the
 * same questions beside it, and lists what only that one finds (docs/engine/real-projects.md).
 *
 * The clones stay in the corpus cache (5 GB for all of them) and nothing is written to them. A
 * run writes every answer to `tmp/qa/<date>/big/<binary>/<project>/`, to be read.
 */
import { existsSync, mkdirSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';

import { fail, ok, step } from '../lib/log.ts';
import { type LostFile, lost, lostText, type Symbols, symbolsOf } from './big-lost.ts';
import { parseArgs } from './lib/args.ts';
import { plainGit } from './lib/checkout.ts';
import { olderUlsp } from './lib/older.ts';
import { corpusDir, REPO_ROOT, reportDir, Scratch, ulspBin, writeReport } from './lib/paths.ts';
import { type Timed, timed } from './lib/proc.ts';
import { QaError } from './lib/stats.ts';
import { markdownTable, mib, ms } from './lib/table.ts';
import { at, list, num, parseEnvelope } from './lib/ulsp.ts';

export interface BigProject {
  name: string;
  language: string;
  url: string;
  commit: string;
  symbols: [string, string];
  file: string;
  question: string;
}

export const BIG_LIST = 'tests/corpus/big.json';
/** A first index of 100,000 files takes minutes; an answer that takes as long is a defect. */
const INDEX_TIMEOUT_MS = 15 * 60_000;
const ANSWER_TIMEOUT_MS = 90_000;

export function parseProjects(json: unknown): BigProject[] {
  const projects = (json as { projects?: BigProject[] }).projects ?? [];
  for (const p of projects) {
    const wrong =
      !/^[a-z][a-z-]*$/.test(p.name) ||
      !/^https:\/\/github\.com\/[\w.-]+\/[\w.-]+$/.test(p.url) ||
      !/^[0-9a-f]{40}$/.test(p.commit) ||
      p.symbols?.length !== 2;
    if (wrong) {
      throw new QaError(
        `${BIG_LIST}: '${p.name}' needs a name, a GitHub url, a whole commit id and two symbols`,
      );
    }
  }
  return projects;
}

/** The questions, in the order they are asked: a name for the report, and what is asked. */
export const questions = (p: BigProject): [name: string, args: string[]][] => [
  ['status', ['status']],
  ['sync', ['sync', '--no-marker']],
  ['map', ['map']],
  ['unreferenced', ['map', '--mode', 'unreferenced']],
  ['relations', ['relations', p.symbols[0]]],
  ['relations 2', ['relations', p.symbols[1]]],
  ['impact', ['impact', p.symbols[0]]],
  ['affected', ['affected', p.file]],
  ['explore', ['explore', p.question]],
  ['search', ['search', p.symbols[0]]],
];

export interface PlaceCheck {
  checked: number;
  /** `path:line` of the places where the name does not stand. */
  wrong: string[];
}

/**
 * Whether the code says what `relations` does: the name of `subject` stands on each line that a
 * proven user is said to use it on. A constructor is called by the name of its type, and an alias
 * by its own, so what is `wrong` is read by a person; a rise of it is a defect.
 */
export function placesHold(data: unknown, linesOf: (path: string) => string[] | null): PlaceCheck {
  const name = String(at(data, 'subject', 'name') ?? '')
    .split(/::|[.#\\]/)
    .at(-1);
  const out: PlaceCheck = { checked: 0, wrong: [] };
  if (!name) return out;
  for (const user of list(at(data, 'incoming'))) {
    const path = String(user.path);
    for (const line of (user.use_lines as number[] | undefined) ?? []) {
      out.checked += 1;
      const text = linesOf(path)?.[line - 1];
      if (!text?.includes(name)) out.wrong.push(`${path}:${line}`);
    }
  }
  return out;
}

/** The questions about a symbol of the list: at that commit it is there, and there is one of it. */
const ABOUT_A_SYMBOL = new Set(['relations', 'relations 2', 'impact', 'search']);

/** What went wrong with one run of the question `name`, or null. */
export function defectOf(name: string, t: Timed): string | null {
  if (t.timedOut) return `no answer in ${ms(t.ms)}`;
  if (t.signal) return `crashed: ${t.signal}`;
  // 0 an answer, 1 "no", 2 the name is none here or several (docs/engine/cli.md).
  if (t.code > 2) return `exit ${t.code}: ${t.stderr.trim().split('\n').at(-1)}`;
  if (t.code === 0 || !ABOUT_A_SYMBOL.has(name)) return null;
  return `exit ${t.code}: ${(t.stderr.trim() || t.stdout.trim()).split('\n')[0]}`;
}

interface Step {
  name: string;
  ms: number;
  cpuMs: number | null;
  rssKib: number | null;
  code: number;
  firstLine: string;
  defect: string | null;
}

interface ProjectRun {
  project: string;
  files: number | null;
  symbols: number | null;
  steps: Step[];
  places: PlaceCheck;
  /** The files with fewer symbols than the older binary finds; none without one. */
  lost?: LostFile[];
}

/** The clone of `p`, made when it is not there: one commit, and the tree of it. */
export async function clone(p: BigProject): Promise<string> {
  const dir = join(corpusDir(), 'big', `${p.name}-${p.commit.slice(0, 12)}`);
  if (existsSync(dir)) return dir;
  step(`${p.name}: fetching ${p.commit.slice(0, 12)}`);
  mkdirSync(dirname(dir), { recursive: true });
  const part = `${dir}.part-${process.pid}`; // whole, or not there
  try {
    await plainGit(['init', '--quiet', part]);
    await plainGit(['-C', part, 'fetch', '--quiet', '--depth', '1', p.url, p.commit]);
    await plainGit(['-C', part, 'checkout', '--quiet', '--detach', 'FETCH_HEAD']);
    renameSync(part, dir);
  } finally {
    rmSync(part, { recursive: true, force: true });
  }
  return dir;
}

async function runProject(
  p: BigProject,
  binary: string,
  answers: string,
  onSymbols?: (found: Symbols) => void,
): Promise<ProjectRun> {
  const root = await clone(p);
  using scratch = new Scratch(`big-${p.name}`);
  mkdirSync(answers, { recursive: true });
  const home = join(scratch.dir, 'home');
  mkdirSync(home);
  const env = { HOME: home, XDG_CACHE_HOME: scratch.cacheHome };
  const steps: Step[] = [];
  const ask = async (name: string, args: string[], timeoutMs: number) => {
    const t = await timed([binary, ...args], { cwd: root, env, scratch: scratch.dir, timeoutMs });
    writeFileSync(join(answers, `${name.replaceAll(' ', '-')}.txt`), t.stdout + t.stderr);
    steps.push({
      name,
      ms: t.ms,
      cpuMs: t.cpuMs,
      rssKib: t.rssKib,
      code: t.code,
      firstLine: t.stdout.split('\n').find((line) => line.trim() !== '') ?? '',
      defect: defectOf(name, t),
    });
    return t;
  };
  step(`${p.name}: ${binary}`);
  const init = await ask('init', ['init', '--no-marker'], INDEX_TIMEOUT_MS);
  if (defectOf('init', init)) {
    return {
      project: p.name,
      files: null,
      symbols: null,
      steps,
      places: placesHold({}, () => null),
    };
  }
  for (const [name, args] of questions(p)) await ask(name, args, ANSWER_TIMEOUT_MS);
  /** The data of a question asked before; a defect in this form of it is one of that step. */
  const json = async (name: string, args: string[]) => {
    const t = await timed([binary, ...args, '--json'], {
      cwd: root,
      env,
      scratch: scratch.dir,
      timeoutMs: ANSWER_TIMEOUT_MS,
    });
    const defect = defectOf(name, t);
    const asked = steps.find((s) => s.name === name);
    if (asked && defect) asked.defect ??= `--json: ${defect}`;
    return parseEnvelope(t.stdout)?.data;
  };
  const status = await json('status', ['status']);
  const texts = new Map<string, string[] | null>();
  const linesOf = (path: string) => {
    const file = join(root, path);
    if (!texts.has(path)) {
      texts.set(path, existsSync(file) ? readFileSync(file, 'utf8').split('\n') : null);
    }
    return texts.get(path) ?? null;
  };
  const places: PlaceCheck = { checked: 0, wrong: [] };
  for (const [name, args] of questions(p).filter(([name]) => name.startsWith('relations'))) {
    const held = placesHold(await json(name, [...args, '--limit', '500']), linesOf);
    places.checked += held.checked;
    places.wrong.push(...held.wrong);
  }
  if (onSymbols) {
    const nodes = join(scratch.dir, 'graph.jsonl');
    const argv = [binary, 'export', '--jsonl', nodes];
    const t = await timed(argv, {
      cwd: root,
      env,
      scratch: scratch.dir,
      timeoutMs: INDEX_TIMEOUT_MS,
    });
    if (t.code !== 0) throw new QaError(`${p.name}: \`${argv.join(' ')}\`: ${t.stderr.trim()}`);
    onSymbols(await symbolsOf(nodes));
  }
  return {
    project: p.name,
    files: num(at(status, 'index', 'files')),
    symbols: num(at(status, 'index', 'symbols')),
    steps,
    places,
  };
}

/** One row a project: the older binary's time before the arrow, where there is one. */
export function report(now: ProjectRun[], before: ProjectRun[]): string {
  const names = [...new Set(now.flatMap((r) => r.steps.map((s) => s.name)))];
  const both = (project: string, show: (r: ProjectRun) => string) => {
    const [a, b] = [before, now].map((runs) => runs.find((r) => r.project === project));
    return [a, b]
      .filter((r) => r !== undefined)
      .map(show)
      .join(' → ');
  };
  const rows = now.map((r) => [
    r.project,
    r.files,
    both(r.project, (x) => mib(x.steps[0]?.rssKib)),
    ...names.map((name) =>
      both(r.project, (x) => {
        const s = x.steps.find((each) => each.name === name);
        return s === undefined ? '—' : s.defect ? 'FAILED' : ms(s.ms);
      }),
    ),
    both(r.project, (x) => `${x.places.checked - x.places.wrong.length}/${x.places.checked}`),
    r.lost?.length ?? '—',
  ]);
  return markdownTable(
    ['project', 'files', 'peak of init', ...names, 'places right', 'files with fewer symbols'],
    rows,
  );
}

export async function bigMain(argv: string[]): Promise<number> {
  const args = parseArgs(argv, ['--against']);
  const all = parseProjects(await Bun.file(join(REPO_ROOT, BIG_LIST)).json());
  const unknown = args.positional.filter((name) => !all.some((p) => p.name === name));
  if (unknown.length > 0) {
    throw new QaError(`no project ${unknown.join(', ')} (${all.map((p) => p.name).join(' ')})`);
  }
  const chosen = all.filter(
    (p) => args.positional.length === 0 || args.positional.includes(p.name),
  );
  using older = new Scratch('big-older');
  const against = args.values['--against'];
  const old = against === undefined ? undefined : await olderUlsp(against, older.dir);
  const dir = join(reportDir(new Date()), 'big');
  const [now, before]: [ProjectRun[], ProjectRun[]] = [[], []];
  // After each project: what stops the run half way takes nothing of an hour's work along.
  const keepReport = (run: ProjectRun) => {
    now.push(run);
    writeFileSync(join(dir, 'big.md'), `${report(now, before)}\n`);
    writeReport(join(dir, 'big.json'), { now, before });
  };
  for (const p of chosen) {
    if (old === undefined) {
      keepReport(await runProject(p, ulspBin(), join(dir, 'now', p.name)));
      continue;
    }
    const found: Symbols[] = [];
    const keep = (symbols: Symbols) => found.push(symbols);
    before.push(await runProject(p, old, join(dir, 'before', p.name), keep));
    const result = await runProject(p, ulspBin(), join(dir, 'now', p.name), keep);
    const [had, has] = found;
    if (had && has) {
      result.lost = lost(had, has);
      writeFileSync(join(dir, 'now', p.name, 'lost.txt'), lostText(result.lost));
    }
    keepReport(result);
  }
  console.log(`\n${report(now, before)}\n\nanswers: ${dir}`);
  const defects = now.flatMap((r) =>
    r.steps.filter((s) => s.defect).map((s) => `${r.project} ${s.name}: ${s.defect}`),
  );
  for (const each of defects) fail(each);
  if (defects.length === 0) ok(`${now.length} projects, every question answered`);
  return defects.length === 0 ? 0 : 1;
}
