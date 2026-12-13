#!/usr/bin/env bun
/**
 * The build hash of an image: a content hash of everything its Dockerfile bakes
 * in. images.yml builds only when no image in the registry carries this hash, so
 * a docs-only commit costs a manifest copy, not a compile.
 *
 * The inputs are READ FROM the Dockerfile's own COPY lines, never listed a second
 * time. Under-coupling is the dangerous direction — a missing input is a change
 * that never ships, and nothing errors — so there is no second list to drift.
 *
 * Hashes git blob ids of the files as they are on disk (tracked or not yet, minus
 * ignored): identical on any machine at the same tree state, independent of
 * mtimes and checkout order, and correct for uncommitted work.
 *
 *   bun run scripts/release/build-hash.ts docker/release.Dockerfile
 */
import { createHash } from 'node:crypto';
import { relative, resolve, sep } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';

/** Context paths a Dockerfile copies in. `COPY --from=<stage>` reads no context. */
export function copySources(dockerfile: string): string[] {
  const sources = new Set<string>();
  // Join continuation lines first: a COPY may span several.
  for (const line of dockerfile.replace(/\\\r?\n/g, ' ').split('\n')) {
    const match = line.match(/^\s*(?:COPY|ADD)\s+(.*)$/i);
    if (!match) continue;
    const words = (match[1] as string).trim().split(/\s+/);
    if (words.some((word) => word.startsWith('--from='))) continue;
    const paths = words.filter((word) => !word.startsWith('--'));
    for (const source of paths.slice(0, -1)) {
      const path = source.replace(/^\.\//, '').replace(/\/$/, '');
      if (path === '' || path === '.' || /[*?[]/.test(path)) {
        throw new Error(
          `build-hash: COPY source '${source}' is the whole context or a glob — name each directory, so the build hash covers exactly what the image contains`,
        );
      }
      sources.add(path);
    }
  }
  return [...sources].sort();
}

/**
 * The git blob id of each file as it is on disk. A tracked file the worktree has
 * not touched already has its id in the index; only modified and untracked
 * files are read and hashed (the vendored grammars are tens of MB). Every input
 * in one call per git command: a call per input made a hash ~30 process
 * spawns, and under a loaded `heavy bin/check` its test crossed bun's 5 s.
 */
async function blobIds(
  inputs: string[],
  files: string[],
  root: string,
): Promise<Map<string, string>> {
  const ids = new Map<string, string>();
  const input = inputs.join(' ');
  const staged = await run(['git', 'ls-files', '-z', '-s', '--', ...inputs], root);
  if (staged.code !== 0) throw new Error(`build-hash: listing ${input} failed: ${staged.stderr}`);
  for (const entry of staged.stdout.split('\0').filter(Boolean)) {
    // `<mode> <blob> <stage>\t<path>`
    const tab = entry.indexOf('\t');
    ids.set(entry.slice(tab + 1), entry.slice(0, tab).split(' ')[1] as string);
  }
  const changed = await run(['git', 'ls-files', '-z', '-m', '--', ...inputs], root);
  if (changed.code !== 0) throw new Error(`build-hash: listing ${input} failed: ${changed.stderr}`);
  const stale = new Set(changed.stdout.split('\0').filter(Boolean));
  const toHash = files.filter((path) => stale.has(path) || !ids.has(path));
  if (toHash.length > 0) {
    const hashed = await run(['git', 'hash-object', '--', ...toHash], root);
    if (hashed.code !== 0) throw new Error(`build-hash: hashing ${input} failed: ${hashed.stderr}`);
    hashed.stdout
      .trim()
      .split('\n')
      .forEach((blob, index) => {
        ids.set(toHash[index] as string, blob);
      });
  }
  return ids;
}

/** 16 hex characters identifying the image's inputs. */
export async function buildHash(given: string, root: string = REPO_ROOT): Promise<string> {
  // Git lists repo-relative paths: `./docker/x` must compare as `docker/x`.
  const dockerfilePath = relative(root, resolve(root, given)).split(sep).join('/');
  const file = Bun.file(`${root}/${dockerfilePath}`);
  if (!(await file.exists())) throw new Error(`build-hash: no ${dockerfilePath} under ${root}`);
  const sources = copySources(await file.text());
  // .dockerignore decides what a COPY can see, so it is an input wherever one exists.
  const inputs = [dockerfilePath, ...(sources.length > 0 ? ['.dockerignore', ...sources] : [])];

  const listed = await run(
    ['git', 'ls-files', '-z', '-co', '--exclude-standard', '--', ...inputs],
    root,
  );
  if (listed.code !== 0) throw new Error(`build-hash: listing ${inputs} failed: ${listed.stderr}`);
  // `-c` lists the index: a file deleted and not yet staged is in no COPY.
  const deleted = await run(['git', 'ls-files', '-z', '-d', '--', ...inputs], root);
  if (deleted.code !== 0)
    throw new Error(`build-hash: listing ${inputs} failed: ${deleted.stderr}`);
  const gone = new Set(deleted.stdout.split('\0'));
  const all = listed.stdout.split('\0').filter((path) => path && !gone.has(path));
  const blobs = await blobIds(inputs, all, root);
  const hash = createHash('sha256');
  for (const input of inputs) {
    const files = all.filter((p) => p === input || p.startsWith(`${input}/`)).sort();
    if (files.length === 0) {
      throw new Error(`build-hash: '${input}' (an input of ${dockerfilePath}) matches no files`);
    }
    for (const path of files) hash.update(`${blobs.get(path)} ${path}\n`);
  }
  return hash.digest('hex').slice(0, 16);
}

if (import.meta.main) {
  const dockerfile = process.argv[2];
  if (!dockerfile) throw new Error('usage: bun run scripts/release/build-hash.ts <Dockerfile>');
  console.log(await buildHash(dockerfile));
}
