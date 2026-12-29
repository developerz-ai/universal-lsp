/**
 * `bin/qa typing [directory] [--changes N] [--files N] [--seed S]`: whether any code ends the
 * process while somebody types it.
 *
 * An editor sends what stands on the screen: a file cut off in the middle, or one with a word
 * missing. A parser gives such text a tree in which any part may be absent, and one reader that
 * does not ask whether it is there ends the daemon, with every editor session on it. 1.5.1 had two
 * such places that ten thousand tests did not know: a `global $x;` outside every function of a PHP
 * file, which is whole and ordinary code, and a Java record without its bracket.
 *
 * Every official plugin's samples, or N files of each extension of `directory`, are changed N times
 * each: cut off behind a word, or without one, drawn by the seed. All of them are indexed. Then each
 * whole file is on disk, a changed one is in the editor, and the language server is asked all that
 * it offers, where the change is and elsewhere.
 *
 * Each text that ends the process is kept in `tmp/qa/<date>/typing/`, and the command exits 1.
 */
import { cpSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { availableParallelism } from 'node:os';
import { basename, dirname, extname, join, resolve } from 'node:path';

import { fail, ok, step } from '../lib/log.ts';
import { runPool } from '../lib/pool.ts';
import { intFlag, type Parsed, parseArgs } from './lib/args.ts';
import { REPO_ROOT, reportDir, Scratch, ulspBin } from './lib/paths.ts';
import { timed } from './lib/proc.ts';
import { fnv1a, QaError } from './lib/stats.ts';
import { listFiles } from './lib/workspace.ts';
import { LspClient, ServerEnded } from './lsp/client.ts';

/** A file as it is while it is typed: `at` is where the change is. */
export interface Typed {
  text: string;
  at: number;
}

export interface Source {
  name: string;
  text: string;
}

/** Longer texts take the time of many short ones, and have no other forms. */
const MOST = 40_000;
const LEAST = 20;
/** Of one group no more are looked for: they are mostly one cause. */
const ENOUGH = 5;

/** `n` texts of `text`, every second one cut off behind a word or a sign, the others without one. */
export function halfTyped(text: string, n: number, seed: string): Typed[] {
  const tokens = [...text.matchAll(/\w+|[^\w\s]/gu)];
  if (tokens.length === 0) return [];
  return Array.from({ length: n }, (_, i) => {
    const token = tokens[fnv1a(`${seed}:${i}`) % tokens.length] as RegExpExecArray;
    const end = token.index + token[0].length;
    const whole = i % 2 === 0;
    return {
      text: text.slice(0, whole ? end : token.index) + (whole ? '' : text.slice(end)),
      at: token.index,
    };
  });
}

/** Line and character, in UTF-16 as a string has them and an editor sends them. */
export function placeOf(text: string, offset: number): { line: number; character: number } {
  const before = text.slice(0, offset);
  return {
    line: before.split('\n').length - 1,
    character: offset - (before.lastIndexOf('\n') + 1),
  };
}

const AT_A_PLACE = [
  ...['definition', 'declaration', 'typeDefinition', 'implementation', 'references', 'hover'],
  ...['completion', 'signatureHelp', 'documentHighlight', 'prepareRename', 'rename', 'codeAction'],
  ...['selectionRange', 'linkedEditingRange', 'prepareCallHierarchy', 'prepareTypeHierarchy'],
];
const OF_A_FILE = [
  ...['documentSymbol', 'foldingRange', 'semanticTokens/full', 'semanticTokens/range'],
  ...['codeLens', 'documentLink', 'inlayHint'],
];
/** What an item of the two `prepare..Hierarchy` is asked for. */
const NEXT: Record<string, string[]> = {
  prepareCallHierarchy: ['callHierarchy/incomingCalls', 'callHierarchy/outgoingCalls'],
  prepareTypeHierarchy: ['typeHierarchy/supertypes', 'typeHierarchy/subtypes'],
};

/** The parameters of every request at once: each takes its own, and leaves the others. */
function parameters(uri: string, text: string, offset: number) {
  const position = placeOf(text, offset);
  const start = { line: position.line, character: 0 };
  return {
    textDocument: { uri },
    position,
    positions: [position],
    range: { start, end: position },
    context: { includeDeclaration: true, diagnostics: [] },
    newName: 'zed',
  };
}

interface Group {
  name: string;
  files: Source[];
}

function inGroup<T>(groups: Map<string, T[]>, name: string): T[] {
  const group = groups.get(name) ?? [];
  groups.set(name, group);
  return group;
}

/** The official samples by their language. */
async function samples(): Promise<Group[]> {
  const root = join(REPO_ROOT, 'tests/plugins');
  const groups = new Map<string, Source[]>();
  const glob = new Bun.Glob('*/*');
  for (const path of [...glob.scanSync({ cwd: root })].sort()) {
    const language = dirname(path);
    if (language === 'kinds' || /\.(golden|txt)$/.test(path)) continue;
    const text = readFileSync(join(root, path), 'utf8');
    inGroup(groups, language).push({ name: basename(path), text });
  }
  return [...groups].map(([name, files]) => ({ name, files }));
}

/** `most` files of each extension of `root`, drawn by the seed. */
async function drawn(root: string, most: number, seed: string): Promise<Group[]> {
  const groups = new Map<string, string[]>();
  for (const path of await listFiles(root)) {
    const kind = extname(path).slice(1);
    if (/^\w+$/.test(kind)) inGroup(groups, kind).push(path);
  }
  return [...groups].map(([name, paths]) => ({
    name,
    files: paths
      .sort((a, b) => fnv1a(`${seed}:${a}`) - fnv1a(`${seed}:${b}`))
      .slice(0, most)
      .map((path, i) => ({
        name: `${i}-${basename(path)}`,
        text: readFileSync(join(root, path), 'utf8'),
      })),
  }));
}

export class Run {
  asked = 0;
  indexed = 0;
  readonly ended: string[] = [];

  constructor(
    private readonly bin: string,
    private readonly scratch: Scratch,
    private readonly out: string,
    private readonly changes: number,
    private readonly seed: string,
  ) {}

  /** Keeps the text that ended the process, for whoever looks for the cause. */
  private keep(group: string, source: Source, typed: Typed, what: string): void {
    mkdirSync(this.out, { recursive: true });
    const path = join(this.out, `${this.ended.length + 1}-${group}-${source.name}`);
    writeFileSync(path, typed.text);
    this.ended.push(`${group}: ${what} ends the process, with ${path}`);
    fail(this.ended.at(-1) as string);
  }

  private env(group: string) {
    const cache = join(this.scratch.dir, 'cache', group);
    mkdirSync(cache, { recursive: true });
    return { XDG_CACHE_HOME: cache, ULSP_NO_UPDATE_CHECK: '1' };
  }

  /** Whether the process got to its end. One that refuses to index says nothing about the text. */
  private async indexes(group: string, root: string): Promise<boolean> {
    const argv = [this.bin, 'init', '--no-marker', root];
    const run = await timed(argv, { scratch: this.scratch.dir, env: this.env(group) });
    if (run.signal !== null || run.code >= 128) return false;
    if (run.code !== 0)
      throw new QaError(`\`${argv.join(' ')}\` exited ${run.code}: ${run.stderr.trim()}`);
    return true;
  }

  /** `ulsp init` over all of them at once, and over each alone where that ended. */
  async index({ name, files }: Group): Promise<void> {
    const root = join(this.scratch.dir, 'broken', name);
    const all = files.flatMap((source) =>
      halfTyped(source.text, this.changes, `${this.seed}:${source.name}`).map((typed, i) => {
        const dir = join(root, `${i}-${source.name}`);
        mkdirSync(dir, { recursive: true });
        writeFileSync(join(dir, source.name), typed.text);
        return { source, typed, dir };
      }),
    );
    this.indexed += all.length;
    if (all.length === 0 || (await this.indexes(name, root))) return;
    let found = 0;
    for (const { source, typed, dir } of all) {
      if (found < ENOUGH && !(await this.indexes(name, dir))) {
        this.keep(name, source, typed, 'ulsp init');
        found += 1;
      }
    }
    if (found > 0) return;
    // None of them does it alone: what several did together is all there is to look at.
    const kept = join(this.out, `${this.ended.length + 1}-${name}`);
    cpSync(root, kept, { recursive: true });
    this.ended.push(`${name}: ulsp init ends over ${all.length} files together, with ${kept}`);
    fail(this.ended.at(-1) as string);
  }

  private async open(group: string, root: string): Promise<LspClient> {
    const lsp = new LspClient([this.bin, 'serve', '--lsp', '--no-daemon'], root, this.env(group));
    const rootUri = Bun.pathToFileURL(root).href;
    await lsp.request('initialize', { processId: process.pid, rootUri, capabilities: {} });
    lsp.notify('initialized', {});
    return lsp;
  }

  private async ask(lsp: LspClient, method: string, params: unknown): Promise<unknown> {
    this.asked += 1;
    try {
      return await lsp.request(method, params, 30_000);
    } catch (error) {
      if (error instanceof ServerEnded || !lsp.answered) throw error;
      return null; // refused, as a rename of a keyword is
    }
  }

  /** All that the server offers, about one text. */
  private async questions(lsp: LspClient, uri: string, { text, at }: Typed, nth: string) {
    const words = [...text.matchAll(/\w+/g)].map((word) => word.index);
    const nearest = words.findLast((word) => word <= at) ?? 0;
    const other = words[fnv1a(nth) % Math.max(words.length, 1)] ?? 0;
    for (const offset of new Set([nearest, Math.min(at, text.length), other])) {
      const params = parameters(uri, text, offset);
      for (const what of AT_A_PLACE) {
        const items = await this.ask(lsp, `textDocument/${what}`, params);
        const [item] = Array.isArray(items) ? items : [];
        for (const next of item === undefined ? [] : (NEXT[what] ?? []))
          await this.ask(lsp, next, { item });
      }
    }
    const range = { start: placeOf(text, 0), end: placeOf(text, text.length) };
    for (const what of OF_A_FILE)
      await this.ask(lsp, `textDocument/${what}`, { textDocument: { uri }, range });
  }

  async edit({ name, files }: Group): Promise<void> {
    const root = join(this.scratch.dir, 'whole', name);
    mkdirSync(root, { recursive: true });
    for (const { name: file, text } of files) writeFileSync(join(root, file), text);
    let lsp = await this.open(name, root);
    let found = 0;
    try {
      for (const source of files) {
        const uri = Bun.pathToFileURL(join(root, source.name)).href;
        const typed = [{ text: source.text, at: 0 }].concat(
          halfTyped(source.text, this.changes, `${this.seed}:${source.name}`),
        );
        for (const [i, each] of typed.entries()) {
          if (found >= ENOUGH) return;
          try {
            lsp.notify('textDocument/didOpen', {
              textDocument: { uri, languageId: name, version: i + 1, text: each.text },
            });
            await this.questions(lsp, uri, each, `${this.seed}:${source.name}:${i}`);
            lsp.notify('textDocument/didClose', { textDocument: { uri } });
          } catch (error) {
            this.keep(name, source, each, `the language server (${(error as Error).message})`);
            found += 1;
            await lsp[Symbol.asyncDispose]();
            lsp = await this.open(name, root);
          }
        }
      }
    } finally {
      await lsp[Symbol.asyncDispose]();
    }
  }
}

export const TYPING_FLAGS = ['--changes', '--files', '--seed'];

export async function typingMain(args: string[]): Promise<number> {
  const p: Parsed = parseArgs(args, TYPING_FLAGS);
  const [directory] = p.positional;
  const seed = String(intFlag(p, '--seed', 1));
  const changes = intFlag(p, '--changes', 12);
  const groups =
    directory === undefined
      ? await samples()
      : await drawn(resolve(directory), intFlag(p, '--files', 25), seed);
  const fit = ({ text }: Source) => text.length >= LEAST && text.length <= MOST;
  const read = groups
    .map(({ name, files }) => ({ name, files: files.filter(fit) }))
    .filter(({ files }) => files.length > 0);
  const files = read.reduce((n, group) => n + group.files.length, 0);
  using scratch = new Scratch('typing');
  const out = join(reportDir(new Date()), 'typing');
  const run = new Run(ulspBin(), scratch, out, changes, seed);
  step(`${files} files of ${read.length} kinds, each changed ${changes} times, seed ${seed}`);
  await runPool(read, Math.max(1, Math.floor(availableParallelism() / 2)), async (group) => {
    await run.index(group);
    await run.edit(group);
  });
  const did = `${run.indexed} half-typed files indexed, ${run.asked} questions asked`;
  if (run.ended.length > 0) {
    fail(`${did}: ${run.ended.length} ended the process`);
    return 1;
  }
  ok(`${did}: the process ended at none`);
  return 0;
}
