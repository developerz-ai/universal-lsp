/**
 * `bin/qa edited [project|directory...] [--files N] [--places N] [--seed S]`: whether a comment at the
 * end of an open file changes an answer about what stands above it.
 *
 * It has to change none, and nobody has to know what the right answer is. An editor shows an edited file
 * nearly always, and is then answered from the text and not from the index: another path through the
 * engine, for the same question. Before 1.7 52 of 10,738 answers differed in twelve projects, with 15,600
 * tests green: a write of a field was a call, and a function of two clauses could not be renamed.
 *
 * Files and the names in them are drawn by the seed. Each is opened as it is and asked about, gets one line
 * of comment as an editor sends it, and is asked the same. What differs is asked a third time without
 * the comment: an answer that does not come back is no better. Exits 1 where one differs, where the server
 * ends, and where nothing was compared. Nothing is written to the project. DEV-TIME ONLY: docs/engine/qa.md.
 */
import { existsSync, mkdirSync, readFileSync, statSync, writeFileSync } from 'node:fs';
import { basename, extname, join, resolve } from 'node:path';

import { REPO_ROOT } from '../lib/git.ts';
import { fail, ok, step } from '../lib/log.ts';
import { BIG_LIST, clone, parseProjects } from './big.ts';
import { intFlag, parseArgs } from './lib/args.ts';
import { reportDir, Scratch, ulspBin, writeReport } from './lib/paths.ts';
import { fnv1a, QaError } from './lib/stats.ts';
import { markdownTable } from './lib/table.ts';
import { listFiles } from './lib/workspace.ts';
import { LspClient, ServerEnded } from './lsp/client.ts';
import { placeOf } from './typing.ts';

/** How a line of comment begins, by the extension of the file. */
const COMMENTS = Object.entries({
  '//': 'c h cc cpp cxx hh hpp go java js jsx mjs cjs ts tsx mts cts rs kt kts swift php cs scala dart',
  '#': 'py rb sh bash ex exs gd pl r',
  '--': 'lua hs sql elm',
  '%': 'erl',
  ';': 'clj',
}).flatMap(([sign, all]) => all.split(' ').map((kind) => [`.${kind}`, sign] as const));
const COMMENT = new Map<string, string>(COMMENTS);

/** Longer ones take the time of many others. */
const MOST_BYTES = 300_000;
const TIMEOUT_MS = 60_000;

/** About a place, and none about the end of the file: a comment there is a token and may be a fold. */
const QUESTIONS = [
  ...['definition', 'declaration', 'typeDefinition', 'implementation', 'references', 'hover'],
  ...['signatureHelp', 'documentHighlight', 'completion', 'prepareRename', 'rename'],
  ...['prepareCallHierarchy', 'prepareTypeHierarchy'],
];
/** What the item of the two `prepare..Hierarchy` is asked for. */
const NEXT: Record<string, string[]> = {
  prepareCallHierarchy: ['callHierarchy/incomingCalls', 'callHierarchy/outgoingCalls'],
  prepareTypeHierarchy: ['typeHierarchy/supertypes', 'typeHierarchy/subtypes'],
};

/** The line that is added, or undefined for a file in which nobody knows how. */
export function commentFor(path: string, text: string): string | undefined {
  const sign = COMMENT.get(extname(path));
  return sign && `${text === '' || text.endsWith('\n') ? '' : '\n'}${sign} a note\n`;
}

/** The offsets of `n` names of `text`, drawn by the seed. */
export function drawnPlaces(text: string, n: number, seed: string): number[] {
  const names = [...text.matchAll(/[A-Za-z_]\w*/g)].map(({ index }) => index);
  const order = new Map(names.map((at) => [at, fnv1a(`${seed}:${at}`)]));
  return names.sort((a, b) => (order.get(a) ?? 0) - (order.get(b) ?? 0)).slice(0, n);
}

/**
 * An answer as it is compared: a line for each thing in it, sorted, for no list here has an order that
 * means something. Without the version of the document, which an edit counts up.
 */
export function plain(answer: unknown): string[] {
  const inOrder = (value: unknown): unknown => {
    if (Array.isArray(value)) return value.map(inOrder).sort(byText);
    if (value === null || typeof value !== 'object') return value;
    const entries = Object.entries(value).filter(([key]) => key !== 'version');
    return Object.fromEntries(entries.sort(byText).map(([key, its]) => [key, inOrder(its)]));
  };
  const rows = (value: unknown, path: string): string[] => {
    if (value === null || typeof value !== 'object') return [`${path}${JSON.stringify(value)}`];
    if (Array.isArray(value)) return value.map((each) => `${path}${JSON.stringify(each)}`);
    return Object.entries(value).flatMap(([key, its]) => rows(its, `${path}${key}: `));
  };
  return rows(inOrder(answer ?? null), '').sort();
}
const byText = (a: unknown, b: unknown) => {
  const [x, y] = [JSON.stringify(a), JSON.stringify(b)];
  return x < y ? -1 : x > y ? 1 : 0;
};

/** What only one of the two has, as a diff shows it; empty where they are alike. */
export function difference(before: readonly string[], after: readonly string[]): string[] {
  const left = [...after];
  const gone = before.filter((row) => {
    const at = left.indexOf(row);
    if (at >= 0) left.splice(at, 1);
    return at < 0;
  });
  return [...gone.map((row) => `- ${row}`), ...left.map((row) => `+ ${row}`)];
}

export interface Changed {
  /** `path:line:column`, from 1. */
  at: string;
  name: string;
  question: string;
  rows: string[];
  /** Whether the first answer came back once the comment was gone. */
  comesBack: boolean;
}

export interface EditedRun {
  files: number;
  places: number;
  /** Answers that were compared, and those with something in them: an empty one proves little. */
  asked: number;
  said: number;
  changed: Changed[];
  /** What ended the run before its time. */
  ended?: string;
}

const NOTHING = plain(null);
const isEmpty = (rows: readonly string[]) => rows.length === 0 || rows.join() === NOTHING.join();

/** All answers about `at`, by their question. A refusal is an answer too: a rename may be refused. */
async function answers(lsp: LspClient, uri: string, text: string, at: number) {
  const out = new Map<string, string[]>();
  const ask = async (method: string, params: object): Promise<unknown> => {
    try {
      const answer = await lsp.request(method, params, TIMEOUT_MS);
      out.set(method, plain(answer));
      return answer;
    } catch (error) {
      if (error instanceof ServerEnded || !lsp.answered) throw error;
      out.set(method, [(error as Error).message]);
      return null;
    }
  };
  const about = {
    textDocument: { uri },
    position: placeOf(text, at),
    context: { includeDeclaration: true },
    newName: 'zorkle',
  };
  for (const question of QUESTIONS) {
    const items = await ask(`textDocument/${question}`, about);
    const [item] = Array.isArray(items) ? items : [];
    if (item !== undefined) for (const next of NEXT[question] ?? []) await ask(next, { item });
  }
  return out;
}

/** One file, opened, edited and closed again. */
async function editedFile(
  lsp: LspClient,
  root: string,
  path: string,
  { places, seed }: { places: number; seed: string },
  run: EditedRun,
): Promise<void> {
  const text = readFileSync(join(root, path), 'utf8');
  const comment = commentFor(path, text);
  if (comment === undefined) return;
  const uri = Bun.pathToFileURL(join(root, path)).href;
  const drawn = drawnPlaces(text, places, `${seed}:${path}`);
  let version = 1;
  const change = (range: object, its: string) =>
    lsp.notify('textDocument/didChange', {
      textDocument: { uri, version: ++version },
      contentChanges: [{ range, text: its }],
    });
  const end = placeOf(text, text.length);
  const languageId = extname(path).slice(1);
  lsp.notify('textDocument/didOpen', { textDocument: { uri, languageId, version, text } });
  const before = [];
  for (const at of drawn) before.push(await answers(lsp, uri, text, at));
  change({ start: end, end }, comment);
  const after = [];
  for (const at of drawn) after.push(await answers(lsp, uri, text, at));
  change({ start: end, end: placeOf(text + comment, text.length + comment.length) }, '');
  run.files += 1;
  run.places += drawn.length;
  for (const [i, at] of drawn.entries()) {
    const [was, is] = [before[i], after[i]] as [Map<string, string[]>, Map<string, string[]>];
    let again: Map<string, string[]> | undefined;
    for (const question of new Set([...was.keys(), ...is.keys()])) {
      const [first, then] = [was.get(question) ?? [], is.get(question) ?? []];
      run.asked += 1;
      if (isEmpty(first) && isEmpty(then)) continue;
      run.said += 1;
      const rows = difference(first, then);
      if (rows.length === 0) continue;
      again ??= await answers(lsp, uri, text, at);
      const { line, character } = placeOf(text, at);
      run.changed.push({
        at: `${path}:${line + 1}:${character + 1}`,
        name: /^\w+/.exec(text.slice(at, at + 80))?.[0] ?? '',
        question,
        rows,
        comesBack: difference(first, again.get(question) ?? []).length === 0,
      });
    }
  }
  lsp.notify('textDocument/didClose', { textDocument: { uri } });
}

/** Of the files that can have a comment, as many of each kind as there are, drawn by the seed. */
async function drawnFiles(root: string, n: number, seed: string): Promise<string[]> {
  const fit = (await listFiles(root)).filter((path) => {
    if (!COMMENT.has(extname(path))) return false;
    const { size } = statSync(join(root, path));
    return size > 0 && size <= MOST_BYTES;
  });
  const order = new Map(fit.map((path) => [path, fnv1a(`${seed}:${path}`)]));
  return fit.sort((a, b) => (order.get(a) ?? 0) - (order.get(b) ?? 0)).slice(0, n);
}

export async function editedProject(
  bin: string,
  root: string,
  { files, places, seed }: { files: number; places: number; seed: string },
): Promise<EditedRun> {
  using scratch = new Scratch('edited');
  const run: EditedRun = { files: 0, places: 0, asked: 0, said: 0, changed: [] };
  await using lsp = new LspClient([bin, 'serve', '--lsp', '--no-daemon'], root, {
    XDG_CACHE_HOME: scratch.cacheHome,
    ULSP_NO_UPDATE_CHECK: '1',
  });
  const rootUri = Bun.pathToFileURL(root).href;
  await lsp.request(
    'initialize',
    { processId: process.pid, rootUri, capabilities: {} },
    15 * TIMEOUT_MS,
  );
  lsp.notify('initialized', {});
  await lsp.settle();
  for (const path of await drawnFiles(root, files, seed)) {
    try {
      await editedFile(lsp, root, path, { places, seed }, run);
    } catch (error) {
      if (!(error instanceof QaError)) throw error;
      // No more can be asked of it, and what was found so far counts.
      run.ended = `${path}: ${error.message}`;
      break;
    }
  }
  return run;
}

/** What makes a run red. */
export function defectsOf(project: string, { said, changed, ended }: EditedRun): string[] {
  const out = ended === undefined ? [] : [`${project} ${ended}`];
  if (said === 0) out.push(`${project}: no answer had anything in it, so nothing was compared`);
  const stay = changed.filter(({ comesBack }) => !comesBack).length;
  if (changed.length > 0)
    out.push(
      `${project}: a comment at the end of the file changed ${changed.length} answers` +
        (stay > 0 ? `, and ${stay} are not as before without it` : ''),
    );
  return out;
}

export const changedText = (changed: readonly Changed[]): string =>
  changed
    .map(
      ({ at, name, question, rows, comesBack }) =>
        `${at} ${name}, ${question}${comesBack ? '' : ' (and not as before without the comment)'}\n` +
        rows.map((row) => `  ${row}\n`).join(''),
    )
    .join('\n');

export const report = (runs: ReadonlyMap<string, EditedRun>): string =>
  markdownTable(
    ['project', 'files', 'places', 'answers', 'not empty', 'changed', 'of them'],
    [...runs].map(([name, { files, places, asked, said, changed }]) => [
      ...[name, files, places, asked, said, changed.length],
      [...Map.groupBy(changed, ({ question }) => question.replace(/^.*\//, ''))]
        .map(([question, all]) => `${question} ${all.length}`)
        .join(', ') || '—',
    ]),
  );

export async function editedMain(argv: string[]): Promise<number> {
  const args = parseArgs(argv, ['--files', '--places', '--seed']);
  const drawn = {
    files: intFlag(args, '--files', 40),
    places: intFlag(args, '--places', 6),
    seed: `${intFlag(args, '--seed', 1)}`,
  };
  const all = parseProjects(await Bun.file(join(REPO_ROOT, BIG_LIST)).json());
  const wanted = args.positional.length > 0 ? args.positional : all.map(({ name }) => name);
  const roots = wanted.map((spec) => {
    const project = all.find(({ name }) => name === spec);
    const dir = resolve(spec);
    if (project) return { name: spec, root: () => clone(project) };
    if (!existsSync(dir) || !statSync(dir).isDirectory())
      throw new QaError(
        `no project and no directory ${spec} (${all.map((p) => p.name).join(' ')})`,
      );
    return { name: basename(dir), root: async () => dir };
  });
  const dir = join(reportDir(new Date()), 'edited');
  mkdirSync(dir, { recursive: true });
  const runs = new Map<string, EditedRun>();
  for (const { name, root } of roots) {
    step(`${name}: ${drawn.places} places in each of ${drawn.files} files, seed ${drawn.seed}`);
    const run = await editedProject(ulspBin(), await root(), drawn);
    runs.set(name, run);
    writeFileSync(join(dir, `${name}.txt`), changedText(run.changed));
    writeFileSync(join(dir, 'edited.md'), `${report(runs)}\n`);
    writeReport(join(dir, 'edited.json'), Object.fromEntries(runs));
  }
  console.log(`\n${report(runs)}\n`);
  const defects = [...runs].flatMap(([name, run]) => defectsOf(name, run));
  for (const each of defects) fail(each);
  if (defects.length > 0) console.error(`   each, with what differs: ${dir}`);
  else ok(`${runs.size} projects: a comment at the end of a file changes no answer above it`);
  return defects.length === 0 ? 0 : 1;
}
