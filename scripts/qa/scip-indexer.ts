/**
 * Running the indexer a manifest row pins (`scip`, tests/corpus/manifest.json) for
 * `bin/qa scip`. DEV-TIME / NIGHTLY ONLY, never a build or runtime dependency.
 *
 * An npm indexer comes from the checked-in lockfile (tests/corpus/scip/npm, every
 * transitive package by integrity hash, no install scripts); any other is downloaded
 * and checked against the row's sha256. Its commands run in the scratch copy with
 * these tokens replaced:
 *
 *   {tools}    the directory holding the indexer's executables
 *   {scratch}  a private directory for whatever else it writes
 *   {out}      where the SCIP index must land
 *   {sources}  a file listing the sources in scope, one path per line
 *   {compdb}   a compile database of the row's `compileFlags` over those sources
 */
import { chmodSync, cpSync, mkdirSync } from 'node:fs';
import { devNull } from 'node:os';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import type { ScipDownload, ScipSpec } from './corpus-manifest.ts';
import { REPO_ROOT } from './lib/paths.ts';
import { timed } from './lib/proc.ts';
import { QaError } from './lib/stats.ts';
import { languageOf } from './lib/workspace.ts';
import { decodeScip, rebase, type ScipIndex } from './scip-decode.ts';

export const NPM_LOCK_DIR = 'tests/corpus/scip/npm';
const TIMEOUT_MS = 20 * 60_000;

/** Git inherited from a hook can refer to the caller's checkout. */
export function scipGitOverrides(env: Record<string, string | undefined>) {
  return {
    ...Object.fromEntries(
      Object.keys(env)
        .filter((key) => key.toUpperCase().startsWith('GIT_'))
        .map((key) => [key, undefined]),
    ),
    GIT_CONFIG_GLOBAL: devNull,
    GIT_CONFIG_NOSYSTEM: '1',
    GIT_CONFIG_COUNT: '1',
    GIT_CONFIG_KEY_0: 'core.excludesFile',
    GIT_CONFIG_VALUE_0: devNull,
  };
}

export async function prepareScipRepository(root: string, env = process.env) {
  for (const argv of [
    ['git', 'init', '-q', '--template='],
    ['git', 'add', '-A'],
    [
      'git',
      '-c',
      'user.email=qa@localhost',
      '-c',
      'user.name=qa',
      '-c',
      `core.hooksPath=${join(root, '.git', 'disabled-hooks')}`,
      'commit',
      '--no-gpg-sign',
      '-qm',
      'qa',
    ],
  ]) {
    const r = await run(argv, root, { ...env, ...scipGitOverrides(env) });
    if (r.code !== 0) throw new QaError(`\`${argv.join(' ')}\` failed: ${r.stderr.trim()}`);
  }
}

async function must(argv: string[], cwd: string): Promise<void> {
  const r = await run(argv, cwd);
  if (r.code !== 0)
    throw new QaError(`\`${argv.join(' ')}\` exited ${r.code}: ${r.stderr.trim().slice(-400)}`);
}

async function curl(url: string, to: string): Promise<void> {
  await must(['curl', '-fsSL', '--retry', '3', '-o', to, url], REPO_ROOT);
}

/** Download one pinned file into `dir`; nothing is unpacked or run before its digest matches. */
export async function installDownload(
  d: ScipDownload,
  dir: string,
  download: (url: string, to: string) => Promise<void> = curl,
): Promise<void> {
  const archive = join(dir, `${d.as}.download`);
  await download(d.url, archive);
  const bytes = await Bun.file(archive).bytes();
  const got = new Bun.CryptoHasher('sha256').update(bytes).digest('hex');
  if (got !== d.sha256)
    throw new QaError(
      `${d.url}: sha256 ${got} ≠ pinned ${d.sha256}; check the release before re-pinning`,
    );
  const dest = join(dir, d.as);
  if (d.unpack === 'tar.gz') await must(['tar', '-xzf', archive, '-C', dir, d.as], dir);
  else await Bun.write(dest, d.unpack === 'gz' ? Bun.gunzipSync(bytes) : bytes);
  chmodSync(dest, 0o755);
}

/** The directory of the row's executables, installed under `dir`. */
async function installTools(spec: ScipSpec, dir: string): Promise<string> {
  mkdirSync(dir);
  if (!spec.downloads) {
    cpSync(join(REPO_ROOT, NPM_LOCK_DIR), dir, { recursive: true });
    await must(['npm', 'ci', '--ignore-scripts', '--no-audit', '--no-fund'], dir);
    return join(dir, 'node_modules', '.bin');
  }
  for (const d of spec.downloads) await installDownload(d, dir);
  return dir;
}

/** The files of `languages` under the row's scope: what the index must cover. */
export function scopedSources(
  files: readonly string[],
  scope: string | undefined,
  languages: readonly string[],
): string[] {
  return files.filter(
    (path) =>
      (!scope || path === scope || path.startsWith(`${scope}/`)) &&
      (languages.includes(languageOf(path) ?? '') ||
        (path.endsWith('.pyi') && languages.includes('python'))),
  );
}

/** One translation unit per C/C++ source file (a header is reached through them). */
export function compileDatabase(root: string, sources: readonly string[], flags: string[]) {
  return sources
    .filter((file) => /\.(?:c|cc|cpp|cxx)$/.test(file))
    .map((file) => ({ directory: root, file, arguments: ['c++', ...flags, '-c', file] }));
}

export function expandTokens(argv: readonly string[], tokens: Record<string, string>): string[] {
  return argv.map((arg) =>
    arg.replace(/\{(\w+)\}/g, (whole, name: string) => {
      const value = tokens[name];
      if (value === undefined) throw new QaError(`unknown token ${whole} in a scip command`);
      return value;
    }),
  );
}

/** Run the row's commands over the scratch copy at `root` (a git repo first: scip-python wants one). */
export async function runIndexer(
  spec: ScipSpec,
  root: string,
  sources: readonly string[],
  scratch: string,
): Promise<{ index: ScipIndex; ms: number }> {
  await prepareScipRepository(root);
  const tools = await installTools(spec, join(scratch, 'tools'));
  const work = join(scratch, 'work');
  mkdirSync(work);
  const tokens = {
    tools,
    scratch: work,
    root,
    out: join(work, 'index.scip'),
    sources: join(work, 'sources.txt'),
    compdb: join(work, 'compile_commands.json'),
  };
  await Bun.write(tokens.sources, `${sources.join('\n')}\n`);
  if (spec.compileFlags)
    await Bun.write(
      tokens.compdb,
      JSON.stringify(compileDatabase(root, sources, spec.compileFlags)),
    );
  let ms = 0;
  for (const command of spec.commands) {
    const argv = expandTokens(command, tokens);
    const t = await timed(argv, {
      cwd: root,
      env: scipGitOverrides(process.env),
      scratch,
      timeoutMs: TIMEOUT_MS,
    });
    ms += t.ms;
    if (t.code !== 0)
      throw new QaError(
        `${spec.indexer}: \`${argv.join(' ')}\` failed (exit ${t.code}${t.timedOut ? ', timed out' : ''}): ` +
          `${(t.stderr.trim() || t.stdout.trim()).slice(-2000)}`,
      );
  }
  const file = Bun.file(tokens.out);
  if (!(await file.exists())) throw new QaError(`${spec.indexer} wrote no index to {out}`);
  return { index: rebase(decodeScip(await file.bytes()), root), ms };
}
