/**
 * Where QA reads and writes. Nothing here touches a target repository: every run
 * works on a scratch copy, with the engine's cache redirected into the scratch dir.
 */
import {
  existsSync,
  lstatSync,
  mkdirSync,
  mkdtempSync,
  realpathSync,
  renameSync,
  rmSync,
  writeFileSync,
} from 'node:fs';
import { homedir } from 'node:os';
import { dirname, isAbsolute, join, resolve } from 'node:path';

import { run } from '../../lib/cmd.ts';
import { REPO_ROOT } from '../../lib/git.ts';
import { scratchDir } from '../../lib/scratch.ts';
import { QaError } from './stats.ts';

export { REPO_ROOT };

/** Fetched corpus tarballs and their extracted trees. Override: ULSP_CORPUS_DIR. */
export function corpusDir(env: Record<string, string | undefined> = process.env): string {
  if (env.ULSP_CORPUS_DIR) return env.ULSP_CORPUS_DIR;
  return join(env.XDG_CACHE_HOME || join(homedir(), '.cache'), 'ulsp-corpus');
}

/** The binary under test. Override: ULSP_BIN (e.g. an asan or release build). */
export function ulspBin(env: Record<string, string | undefined> = process.env): string {
  // Absolute: MCP sessions spawn the server from inside the scratch copy.
  const bin = resolve(env.ULSP_BIN || join(REPO_ROOT, 'build/dev/ulsp'));
  if (!existsSync(bin)) {
    throw new QaError(`no ulsp binary at ${bin} (fix: \`bin/dev build\`, or set ULSP_BIN)`);
  }
  return bin;
}

/** `tmp/qa/<YYYY-MM-DD>/` under the repo (gitignored). */
export function reportDir(now: Date, root = REPO_ROOT): string {
  let dir = realpathSync(root);
  for (const component of ['tmp', 'qa', now.toISOString().slice(0, 10)]) {
    dir = join(dir, component);
    if (lstatSync(dir, { throwIfNoEntry: false })?.isSymbolicLink())
      throw new QaError(
        `QA report directory ${dir} is a symlink. Use a directory in the checkout.`,
      );
    mkdirSync(dir, { recursive: true });
  }
  return dir;
}

/** Publish a complete JSON report from a private directory on the same filesystem. */
export function writeReport(path: string, report: unknown): void {
  const stage = mkdtempSync(join(dirname(path), '.report-'));
  try {
    const file = join(stage, 'report.json');
    writeFileSync(file, `${JSON.stringify(report, null, 2)}\n`);
    renameSync(file, path);
  } finally {
    rmSync(stage, { recursive: true, force: true });
  }
}

/**
 * The main checkout's root, even from a git worktree: local corpus entries are
 * siblings of the main checkout (`../<name>`), not of `.claude/worktrees/<x>`.
 */
export async function mainCheckoutRoot(): Promise<string> {
  const res = await run(
    ['git', 'rev-parse', '--path-format=absolute', '--git-common-dir'],
    REPO_ROOT,
  );
  if (res.code !== 0) return REPO_ROOT;
  return dirname(res.stdout.trim());
}

export function resolveLocal(path: string, mainRoot: string): string {
  return isAbsolute(path) ? path : resolve(mainRoot, path);
}

/**
 * A scratch directory removed by `dispose()` — use with `using`, so a thrown check
 * cannot leave gigabytes of copied corpus behind.
 */
export class Scratch implements Disposable {
  private readonly owned;
  readonly dir: string;
  constructor(label: string) {
    this.owned = scratchDir(`ulsp-qa-${label}-`);
    this.dir = this.owned.dir;
  }
  /** XDG_CACHE_HOME for every engine process this run starts. */
  get cacheHome(): string {
    const d = join(this.dir, 'xdg-cache');
    mkdirSync(d, { recursive: true });
    return d;
  }
  [Symbol.dispose](): void {
    this.owned[Symbol.dispose]();
  }
}
