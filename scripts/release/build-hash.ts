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

/** 16 hex characters identifying the image's inputs. */
export async function buildHash(dockerfilePath: string, root: string = REPO_ROOT): Promise<string> {
  const file = Bun.file(`${root}/${dockerfilePath}`);
  if (!(await file.exists())) throw new Error(`build-hash: no ${dockerfilePath} under ${root}`);
  const sources = copySources(await file.text());
  // .dockerignore decides what a COPY can see, so it is an input wherever one exists.
  const inputs = [dockerfilePath, ...(sources.length > 0 ? ['.dockerignore', ...sources] : [])];

  const hash = createHash('sha256');
  for (const input of inputs) {
    const listed = await run(
      ['git', 'ls-files', '-z', '-co', '--exclude-standard', '--', input],
      root,
    );
    if (listed.code !== 0) throw new Error(`build-hash: listing ${input} failed: ${listed.stderr}`);
    const files = listed.stdout.split('\0').filter(Boolean).sort();
    if (files.length === 0) {
      throw new Error(`build-hash: '${input}' (an input of ${dockerfilePath}) matches no files`);
    }
    const ids = await run(['git', 'hash-object', '--', ...files], root);
    if (ids.code !== 0) throw new Error(`build-hash: hashing ${input} failed: ${ids.stderr}`);
    const blobs = ids.stdout.trim().split('\n');
    files.forEach((path, index) => {
      hash.update(`${blobs[index]} ${path}\n`);
    });
  }
  return hash.digest('hex').slice(0, 16);
}

if (import.meta.main) {
  const dockerfile = process.argv[2];
  if (!dockerfile) throw new Error('usage: bun run scripts/release/build-hash.ts <Dockerfile>');
  console.log(await buildHash(dockerfile));
}
