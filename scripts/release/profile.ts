#!/usr/bin/env bun
/**
 * Takes the profile of the release binary: runs the binary that counts over the work of a day and
 * packs what it counted, for cmake/ReleaseStatic.cmake (docs/engine/releasing.md#the-profile). When a
 * part of the work fails it does the rest, says what failed, and packs the counts elsewhere: the binary
 * is half an hour's build, and half a profile is no profile to release with.
 *
 *   bun run scripts/release/profile.ts [<binary>]     writes cmake/profiles/<this system>.tar.zst
 *
 * The binary is one built with ULSP_PROFILE=generate, by default where the build of this system
 * leaves it. profile.yml runs this on a runner of each system, `bin/dev profile-release` starts that:
 * a static function is known by the path of its file, so the counts fit a build at the same path alone.
 *
 * A program writes its counts when it returns from `main`. One that ends by `_Exit` or a signal writes
 * none and says nothing, so each step here looks for them. The daemon may end so, hence `--no-daemon`.
 */
import {
  appendFileSync,
  cpSync,
  existsSync,
  mkdirSync,
  readdirSync,
  readFileSync,
  realpathSync,
  statSync,
} from 'node:fs';
import { join, resolve, sep } from 'node:path';

import { cli } from '../lib/cli.ts';
import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { fail, ok, step } from '../lib/log.ts';
import { replaceFile } from '../lib/replace-file.ts';
import { scratchDir } from '../lib/scratch.ts';
import { resolveTarget } from '../qa/corpus.ts';
import { timed } from '../qa/lib/proc.ts';
import { questionsOf } from '../qa/lib/questions.ts';
import { QaError } from '../qa/lib/stats.ts';
import { LspClient } from '../qa/lsp/client.ts';
import { McpClient } from '../qa/mcp/client.ts';
import { type Obj, resultOf, textOf, toolsOf } from '../qa/mcp/shapes.ts';
import { settleAll } from '../qa/soak.ts';
import { profdataOf, toolchain } from './native-build.ts';

/** A project of each language that most people have, pinned in tests/corpus/manifest.json. */
const CORPUS = ['fastapi', 'ripgrep', 'hono', 'rack', 'chi', 'javapoet', 'fmt'];
/** What may end with 1, which says that nothing matches. Of any other command it says that it failed. */
const MAY_FIND_NOTHING = ['explore', 'search', 'path', 'affected'];
/**
 * What a tool is asked beside the arguments that it requires: without these it answers with an error, and
 * the profile has nothing of its work. `rename` and `edit_symbol` write nothing without `apply`.
 */
const alsoAsked = ([symbol = '']: string[], file: string): Record<string, Obj> => ({
  symbol: { handle: symbol },
  impact: { handles: [symbol] },
  structural_search: { pattern: '$F($$$ARGS)', lang: file.split('.').at(-1) ?? '' },
  edit_symbol: { op: 'delete' },
  rename: { new_name: 'called_otherwise' },
  trace_to_symbols: { trace: `  at ${file}:1` },
});
/** Of these an error may be the answer: whether the call fits depends on the symbol, or on its language. */
const MAY_NOT_FIT = ['structural_search', 'edit_symbol', 'rename'];
/** One question of the binary may take: it counts, and that takes it several times as long. */
const PATIENCE_MS = 300_000;
/**
 * After that the work is over, in the middle of a project too: all of them take two minutes. The step of
 * profile.yml ends after 45, with nothing packed, and the rest of those is for the corpus before the work
 * and the merge after it.
 */
export const WORK_MS = 15 * 60_000;

/** This system as CMake calls it, in lower case, and where its build leaves the binary. */
export const SYSTEMS: Partial<Record<NodeJS.Platform, { name: string; binary: string }>> = {
  linux: { name: 'linux', binary: 'out/ulsp' },
  darwin: { name: 'darwin', binary: 'build/release-static/ulsp' },
  win32: { name: 'windows', binary: 'build/release-static/ulsp.exe' },
};

/** Where the counts go when a part of the work failed. */
export const UNFINISHED = 'out/unfinished';

export class ProfileError extends Error {}

/**
 * A tar of one file: nobody's, and of no day. `tar` and `cmake -E tar` write into it who packed it
 * and when, so the same counts would be other bytes, with a name in them.
 */
export function tarOf(name: string, content: Uint8Array): Uint8Array {
  const tar = new Uint8Array(512 + Math.ceil(content.length / 512) * 512 + 1024);
  const put = (at: number, text: string) => tar.set(new TextEncoder().encode(text), at);
  put(0, name);
  put(100, '0000644\0');
  put(108, '0000000\0');
  put(116, '0000000\0');
  put(124, `${content.length.toString(8).padStart(11, '0')}\0`);
  put(136, '00000000000\0');
  put(156, '0');
  put(257, 'ustar\0');
  put(263, '00');
  // The sum is over the header with blanks in its own place.
  put(148, '        ');
  const sum = tar.subarray(0, 512).reduce((all, byte) => all + byte, 0);
  put(148, `${sum.toString(8).padStart(6, '0')}\0 `);
  tar.set(content, 512);
  return tar;
}

export const packed = (name: string, content: Uint8Array): Uint8Array =>
  // The highest level there is. What it needs of who reads it is a window of the content, 10 MB, and
  // each reader takes 128: cmake's own on macOS and Windows, and Alpine's.
  Bun.zstdCompressSync(tarOf(name, content), { level: 22 });

type Env = Record<string, string>;

/** The binary at work, each step with a directory for what it counts. */
class Work {
  private steps = 0;
  constructor(
    private readonly binary: string,
    private readonly scratch: string,
    private readonly home: Env,
    private readonly patienceMs: number,
    /** When all the work is over, by performance.now(). */
    private readonly ends: number,
  ) {}

  /** What one question may take now. Never 0, which is no limit to who waits. */
  private patience = () => Math.max(1, Math.min(this.patienceMs, this.ends - performance.now()));

  /** Ends the server with the work: some waits for it have a limit of their own. */
  private endInTime(client: McpClient | LspClient): Disposable {
    const timer = setTimeout(() => client.proc.kill('SIGKILL'), this.ends - performance.now());
    return { [Symbol.dispose]: () => clearTimeout(timer) };
  }

  /** Does `work` with the environment it is given, and looks whether that left any counts. */
  async counted(what: string, work: (env: Env) => Promise<void>): Promise<void> {
    const dir = join(this.scratch, 'counts', String(++this.steps));
    mkdirSync(dir);
    await work({ ...this.home, LLVM_PROFILE_FILE: join(dir, '%p.profraw') });
    if (!readdirSync(dir).some((file) => statSync(join(dir, file)).size > 0))
      throw new ProfileError(
        `${what}: it ended and wrote no counts. Was it built with ULSP_PROFILE=generate, and does it ` +
          'end by a return from main? _Exit and a signal write none',
      );
  }

  /** `ulsp <args>` in `project`: what it says. */
  async ask(project: string, ...args: string[]): Promise<string> {
    let said = '';
    await this.counted(`ulsp ${args.join(' ')}`, async (env) => {
      const timeoutMs = Math.round(this.patience());
      const done = await timed([this.binary, ...args], {
        ...{ cwd: project, env, scratch: this.scratch, timeoutMs },
      });
      if (done.timedOut)
        throw new ProfileError(`ulsp ${args.join(' ')} did not end in ${timeoutMs / 1000} s`);
      if (done.code > (MAY_FIND_NOTHING.includes(args[0] ?? '') ? 1 : 0))
        throw new ProfileError(`ulsp ${args.join(' ')} exited ${done.code}: ${done.stderr.trim()}`);
      said = done.stdout;
    });
    return said;
  }

  /** An agent's session: every tool once. */
  async mcp(project: string, about: { symbols: string[]; files: string[] }): Promise<void> {
    await this.counted('ulsp serve --mcp', async (env) => {
      await using client = new McpClient(this.serve('--mcp'), project, env);
      using _end = this.endInTime(client);
      const ask = async (method: string, params: Parameters<McpClient['request']>[1]) => {
        const { msg } = await client.request(method, params, this.patience());
        if (msg === null) throw new ProfileError(`no answer to ${method}: ${client.stderr.trim()}`);
        return resultOf(msg);
      };
      await ask('initialize', {
        protocolVersion: '2025-06-18',
        capabilities: {},
        clientInfo: { name: 'profile', version: '1' },
      });
      client.notify('notifications/initialized');
      await settleAll(client);
      const also = alsoAsked(about.symbols, about.files[0] ?? '');
      for (const { tool, args } of questionsOf(toolsOf(await ask('tools/list', {})), [about])) {
        const asked = { ...args, ...also[tool] };
        const said = await ask('tools/call', { name: tool, arguments: asked });
        if (said?.isError === false || (said?.isError === true && MAY_NOT_FIT.includes(tool)))
          continue;
        const call = `${tool} ${JSON.stringify(asked)}`;
        throw new ProfileError(`${call} was answered with an error: ${textOf(said).trim()}`);
      }
      const { code } = await client.closeAndTimeExit(this.patience());
      if (code !== 0) throw new ProfileError(`ulsp serve --mcp exited ${code} at its end`);
    });
  }

  /** An editor's: a file is opened, looked through and typed in. */
  async lsp(project: string, file: string): Promise<void> {
    await this.counted('ulsp serve --lsp', async (env) => {
      await using client = new LspClient(this.serve('--lsp'), project, env);
      using _end = this.endInTime(client);
      const ask = (method: string, params: object) =>
        client.request(method, params, this.patience());
      const folder = Bun.pathToFileURL(project).href;
      await ask('initialize', {
        processId: process.pid,
        rootUri: folder,
        workspaceFolders: [{ uri: folder, name: 'profile' }],
        capabilities: {
          textDocument: { documentSymbol: { hierarchicalDocumentSymbolSupport: true } },
        },
      });
      client.notify('initialized', {});
      await client.settle();
      const uri = Bun.pathToFileURL(join(project, file)).href;
      const text = readFileSync(join(project, file), 'utf8');
      const textDocument = { uri };
      client.notify('textDocument/didOpen', {
        textDocument: { uri, languageId: file.split('.').at(-1), version: 1, text },
      });
      const symbols = (await ask('textDocument/documentSymbol', { textDocument })) as Array<{
        selectionRange: { start: { line: number; character: number } };
      }>;
      await ask('textDocument/semanticTokens/full', { textDocument });
      await ask('textDocument/foldingRange', { textDocument });
      for (const { selectionRange } of symbols.slice(0, 5)) {
        const at = { textDocument, position: selectionRange.start };
        for (const what of ['hover', 'definition', 'documentHighlight', 'completion'])
          await ask(`textDocument/${what}`, at);
        await ask('textDocument/references', { ...at, context: { includeDeclaration: true } });
      }
      client.notify('textDocument/didChange', {
        textDocument: { uri, version: 2 },
        contentChanges: [{ text: `${text}\n` }],
      });
      await ask('textDocument/documentSymbol', { textDocument });
      await ask('workspace/symbol', { query: 'open' });
      await client.shutdown(this.patience());
    });
  }

  private readonly serve = (protocol: '--mcp' | '--lsp') => [
    this.binary,
    'serve',
    protocol,
    '--no-daemon',
  ];

  /** What is done in one project, a copy: indexed, questioned, edited and served. */
  async project(dir: string): Promise<void> {
    await this.ask(dir, 'init');
    await this.ask(
      dir,
      'explore',
      'where',
      'is',
      'a',
      'request',
      'handled',
      'and',
      'who',
      'calls',
      'it',
    );
    const found = await this.ask(dir, 'search', 'open', 'get', 'parse', '--json');
    const symbols = [...new Set(found.match(/#[0-9a-f]{6}\b/g))].slice(0, 3);
    if (symbols.length === 0) throw new ProfileError(`nothing is found to ask about`);
    for (const symbol of symbols)
      for (const verb of ['symbol', 'relations', 'impact']) await this.ask(dir, verb, symbol);
    await this.ask(dir, 'path', symbols[0] as string, symbols.at(-1) as string);
    await this.ask(dir, 'map');
    const listed = [...new Bun.Glob('**/*.*').scanSync({ cwd: dir })];
    const files = listed.map((path) => path.split(sep).join('/')).sort();
    // One in forty of the first ones, as a pull or an agent leaves them.
    const edited = files.slice(0, 400).filter((_, i) => i % 40 === 39);
    for (const file of edited) appendFileSync(join(dir, file), '\n');
    await this.ask(dir, 'sync');
    await this.ask(dir, 'affected', ...edited);

    const at = await this.ask(dir, 'symbol', symbols[0] as string, '--json');
    const [first] = (JSON.parse(at) as { data: { symbols: Array<{ path: string }> } }).data.symbols;
    if (first === undefined) throw new ProfileError(`${symbols[0]} is in no file: ${at}`);
    const file = first.path;
    await this.mcp(dir, { symbols, files: [file] });
    await this.lsp(dir, file);
  }
}

/** Runs it, and throws its own words when it fails. */
async function must(argv: string[], env?: Record<string, string | undefined>): Promise<string> {
  const done = await run(argv, REPO_ROOT, env);
  if (done.code !== 0)
    throw new ProfileError(`${argv.join(' ')}\nexited ${done.code}: ${done.stderr.trim()}`);
  return done.stdout;
}

/** The corpus, this repository and its samples of every language, each a copy under `dir`. */
async function projects(dir: string): Promise<string[]> {
  await must([process.execPath, 'run', 'scripts/qa/main.ts', 'corpus', 'fetch', ...CORPUS]);
  for (const name of CORPUS)
    cpSync((await resolveTarget(name)).root, join(dir, name), { recursive: true });
  await must(['git', 'checkout-index', '--all', `--prefix=${dir}/ulsp/`]);
  cpSync(join(REPO_ROOT, 'tests/plugins'), join(dir, 'samples'), { recursive: true });
  return [...CORPUS, 'ulsp', 'samples'].map((name) => join(dir, name));
}

/**
 * The arguments of llvm-profdata that make `<at>/counts` one profile, `<at>/profdata`.
 *
 * Not with `--sparse`, which leaves out what never ran. The file is half as large then and the binary 5 %
 * larger: of a function that is not in it the compiler knows nothing and makes it fast, of one with a
 * count of zero it knows that it is cold (docs/engine/performance.md, 2026-12-30).
 */
export function mergeOf(at: string, whole = true): string[] {
  // Who was killed as it wrote leaves half a file, which is an error where nothing failed.
  const files = whole ? [] : ['--failure-mode=all'];
  return ['merge', ...files, '-o', `${at}/profdata`, `${at}/counts`];
}

/** An llvm-profdata of this machine, and the environment it runs in. */
interface Tool {
  path: string;
  env: Record<string, string | undefined>;
}

/**
 * Everything under `<dir>/counts` as one profile, by the tool of the compiler that will read it. Without
 * `tool` that is the one of the container that builds for Linux.
 */
export async function merged(dir: string, whole: boolean, tool?: Tool): Promise<Uint8Array> {
  if (tool !== undefined) await must([tool.path, ...mergeOf(dir, whole)], tool.env);
  else {
    // No other LLVM may write what an older one reads.
    const dockerfile = await Bun.file(`${REPO_ROOT}/docker/release.Dockerfile`).text();
    const image = /^FROM (\S+) AS build$/m.exec(dockerfile)?.[1];
    if (image === undefined) throw new ProfileError('docker/release.Dockerfile has no stage build');
    const command = `apk add --no-cache llvm > /dev/null && llvm-profdata ${mergeOf('/w', whole).join(' ')}`;
    await must(['docker', 'run', '--rm', '-v', `${dir}:/w`, image, 'sh', '-c', command]);
  }
  return Bun.file(join(dir, 'profdata')).bytes();
}

/**
 * The one of the compiler that builds here (native-build.ts), asked for and not read from a build tree:
 * whoever goes on with the binary of a run that failed has none.
 */
async function toolHere(): Promise<Tool | undefined> {
  if (process.platform === 'linux') return undefined;
  const env = await toolchain();
  return { path: await profdataOf(env), env };
}

/**
 * Takes the counts of `binary` at work in each of `dirs`; they are in `<scratch>/counts` then. Says what
 * failed, one line for each project where something did.
 */
export async function count(
  binary: string,
  dirs: string[],
  scratch: string,
  { patienceMs = PATIENCE_MS, workMs = WORK_MS } = {},
): Promise<string[]> {
  const home: Env = { ULSP_NO_UPDATE_CHECK: '1' };
  for (const name of ['XDG_CACHE_HOME', 'XDG_STATE_HOME', 'XDG_RUNTIME_DIR']) {
    home[name] = join(scratch, name);
    mkdirSync(home[name], { mode: 0o700 });
  }
  mkdirSync(join(scratch, 'counts'));
  const ends = performance.now() + workMs;
  const work = new Work(binary, scratch, home, patienceMs, ends);
  const failed: string[] = [];
  for (const dir of dirs) {
    const name = dir.split(/[\\/]/).at(-1);
    step(`${name}: indexed, questioned, edited, served to an agent and an editor`);
    try {
      if (performance.now() > ends) throw new ProfileError('not begun');
      await work.project(dir);
    } catch (error) {
      // A server that was ended for the time fails whatever is asked of it, by an error of the pipe too.
      const late = performance.now() > ends;
      if (!(late || error instanceof ProfileError || error instanceof QaError)) throw error;
      const why = late ? `, when the ${workMs / 60_000} minutes for all the work were over` : '';
      failed.push(`${name}: ${(error as Error).message}${why}`);
      fail(failed.at(-1) as string);
    }
  }
  return failed;
}

if (import.meta.main) {
  const { args } = cli({
    usage: 'bun run scripts/release/profile.ts [<binary>]',
    about: 'Takes the profile of the release binary from one built with ULSP_PROFILE=generate.',
    args: [0, 1],
  });
  const system = SYSTEMS[process.platform];
  if (system === undefined) {
    fail(`no binary is released for ${process.platform}`);
    process.exit(1);
  }
  const binary = resolve(REPO_ROOT, args[0] ?? system.binary);
  if (!existsSync(binary)) {
    fail(
      `there is no ${binary}. Fix: bin/dev profile-release builds it on a runner of each system`,
    );
    process.exit(2);
  }
  using scratch = scratchDir('ulsp-profile-');
  // As the server spells it: a link on macOS, a short name on Windows.
  const dir = realpathSync.native(scratch.dir);
  try {
    // Before the work, which is for nothing without it.
    const tool = await toolHere();
    mkdirSync(join(dir, 'projects'));
    const failed = await count(binary, await projects(join(dir, 'projects')), dir);
    const whole = failed.length === 0;
    const profile = await merged(dir, whole, tool);
    const out = `${whole ? 'cmake/profiles' : UNFINISHED}/${system.name}.tar.zst`;
    replaceFile(join(REPO_ROOT, out), packed(`${system.name}.profdata`, profile));
    const kib = (bytes: number) => `${Math.round(bytes / 1024)} KiB`;
    const size = `${kib(statSync(join(REPO_ROOT, out)).size)}, unpacked ${kib(profile.length)}`;
    if (whole) ok(`${out}: ${size}`);
    else {
      fail(
        `${failed.length} project(s) failed, so this is no profile. What was counted: ${out}, ${size}`,
      );
      process.exit(1);
    }
  } catch (error) {
    if (!(error instanceof ProfileError)) throw error;
    fail(error.message);
    process.exit(1);
  }
}
