/**
 * `bin/qa corpus [list | fetch [--pin] [name...]]`
 *
 * fetch: downloads each pinned tarball into the corpus cache (~/.cache/ulsp-corpus),
 * checks its sha256 against the manifest, extracts it once. `--pin` resolves the tag
 * to a commit, refreshes the cached tree and records commit + sha256 instead.
 * Local rows are never fetched and never written to: QA copies them on read.
 */
import { Database } from 'bun:sqlite';
import {
  existsSync,
  mkdirSync,
  mkdtempSync,
  renameSync,
  rmSync,
  statSync,
  writeFileSync,
} from 'node:fs';
import { basename, dirname, join, resolve } from 'node:path';

import { run } from '../lib/cmd.ts';
import { fail, ok, step, warn } from '../lib/log.ts';
import {
  type CorpusRepo,
  fetchedDir,
  loadManifest,
  peeledCommit,
  saveManifest,
  tarballUrl,
} from './corpus-manifest.ts';
import { corpusDir, mainCheckoutRoot, REPO_ROOT, resolveLocal } from './lib/paths.ts';
import { QaError } from './lib/stats.ts';
import { markdownTable } from './lib/table.ts';

/** A repo QA can index: where its tree is, and which part of it. */
export interface Target {
  name: string;
  root: string;
  subdir?: string;
  /** `name@commit` for fetched rows, `local` / `self` otherwise. */
  pin: string;
  revision?: string;
}

async function must(argv: string[]): Promise<string> {
  const res = await run(argv);
  if (res.code !== 0)
    throw new QaError(`\`${argv.join(' ')}\` exited ${res.code}: ${res.stderr.trim()}`);
  return res.stdout;
}

/** Resolve a manifest name, or a directory path, to a tree on disk. */
export async function resolveTarget(spec: string): Promise<Target> {
  const m = await loadManifest();
  const r = m.repos.find((x) => x.name === spec);
  if (!r) {
    const dir = resolve(spec);
    if (existsSync(dir) && statSync(dir).isDirectory()) {
      return { name: basename(dir), root: dir, pin: 'path' };
    }
    const names = m.repos.map((x) => x.name).join(', ');
    throw new QaError(`no corpus repo or directory "${spec}" (manifest names: ${names})`);
  }
  if (r.self) return { name: r.name, root: REPO_ROOT, subdir: r.subdir, pin: 'self' };
  if (r.local !== undefined) {
    const root = resolveLocal(r.local, await mainCheckoutRoot());
    if (!existsSync(root)) throw new QaError(`${r.name}: local checkout ${root} does not exist`);
    return { name: r.name, root, subdir: r.subdir, pin: 'local' };
  }
  const root = fetchedDir(corpusDir(), r);
  if (!existsSync(join(root, '.complete'))) {
    throw new QaError(`${r.name} is not fetched (fix: bin/qa corpus fetch ${r.name})`);
  }
  return {
    name: r.name,
    root,
    subdir: r.subdir,
    pin: `${r.tag}@${r.commit?.slice(0, 12)}`,
    revision: r.commit,
  };
}

async function sha256(path: string): Promise<string> {
  const h = new Bun.CryptoHasher('sha256');
  h.update(await Bun.file(path).arrayBuffer());
  return h.digest('hex');
}

async function downloadArchive(url: string, archive: string): Promise<void> {
  await must(['curl', '-fsSL', '--retry', '3', '-o', archive, url]);
}

function publishCorpus(partial: string, dest: string, staging: string, refresh: boolean): void {
  const locks = join(dirname(dest), '.publish');
  mkdirSync(locks, { recursive: true });
  // SQLite releases its per-pin filesystem lock even if a worker exits. Hold
  // it only across the final recheck and renames, after archive verification.
  using lock = new Database(join(locks, `${basename(dest)}.sqlite`));
  lock.run('PRAGMA busy_timeout = 5000');
  lock
    .transaction(() => {
      if (!refresh && existsSync(join(dest, '.complete'))) return;
      const displaced = join(staging, 'previous');
      if (existsSync(dest)) renameSync(dest, displaced);
      try {
        renameSync(partial, dest);
      } catch (error) {
        if (existsSync(displaced) && !existsSync(dest)) renameSync(displaced, dest);
        throw error;
      }
    })
    .immediate();
}

export async function fetchOne(
  r: CorpusRepo,
  corpus: string,
  pin: boolean,
  download = downloadArchive,
): Promise<void> {
  if (!r.url || !r.tag) return;
  if (pin) {
    const ls = await must([
      'git',
      'ls-remote',
      r.url,
      `refs/tags/${r.tag}`,
      `refs/tags/${r.tag}^{}`,
    ]);
    const commit = peeledCommit(ls, r.tag);
    if (!commit) throw new QaError(`${r.name}: tag ${r.tag} not found at ${r.url}`);
    r.commit = commit;
  }
  const dest = fetchedDir(corpus, r);
  if (!pin && existsSync(join(dest, '.complete'))) {
    ok(`${r.name}: cached at ${dest}`);
    return;
  }
  // Every worktree can fetch into the same corpus cache. Keep both partial
  // inputs private and publish only a completely extracted checkout.
  const staging = mkdtempSync(join(corpus, '.fetch-'));
  try {
    const archive = join(staging, 'archive.tar.gz');
    step(`${r.name}: ${tarballUrl(r)}`);
    await download(tarballUrl(r), archive);
    const got = await sha256(archive);
    if (pin) {
      r.sha256 = got;
    } else if (got !== r.sha256) {
      throw new QaError(
        `${r.name}: tarball sha256 ${got} ≠ pinned ${r.sha256}. GitHub re-generated the archive ` +
          'or the pin is wrong — re-run with --pin after checking the commit, never edit the hash by hand.',
      );
    }
    if (pin || !existsSync(join(dest, '.complete'))) {
      const partial = join(staging, 'tree');
      mkdirSync(partial);
      await must(['tar', '-xzf', archive, '-C', partial, '--strip-components=1']);
      writeFileSync(join(partial, '.complete'), `${r.commit}\n`);
      publishCorpus(partial, dest, staging, pin);
    }
  } finally {
    rmSync(staging, { recursive: true, force: true });
  }
  ok(`${r.name}: ${dest}`);
}

export async function corpusMain(argv: string[]): Promise<number> {
  const [sub = 'list', ...rest] = argv;
  const pin = rest.includes('--pin');
  const names = rest.filter((a) => !a.startsWith('--'));
  const m = await loadManifest(pin);
  const corpus = corpusDir();
  if (sub === 'list') {
    const rows = await Promise.all(
      m.repos.map(async (r) => {
        let where = '';
        let ready = false;
        try {
          const t = await resolveTarget(r.name);
          where = t.root;
          ready = true;
        } catch (e) {
          where = (e as Error).message;
        }
        const kind = r.self ? 'self' : r.local !== undefined ? 'local' : 'fetched';
        const pinCol = r.url ? `${r.tag} @ ${r.commit?.slice(0, 12)}` : (r.local ?? '.');
        return [r.name, kind, pinCol, r.subdir ?? '', r.languages.join(' '), ready, where];
      }),
    );
    console.log(
      markdownTable(['repo', 'kind', 'pin', 'subdir', 'languages', 'ready', 'where'], rows),
    );
    return 0;
  }
  if (sub !== 'fetch') throw new QaError(`usage: bin/qa corpus [list | fetch [--pin] [name...]]`);
  const unknown = names.filter((n) => !m.repos.some((r) => r.name === n));
  if (unknown.length) throw new QaError(`unknown corpus repo(s): ${unknown.join(', ')}`);
  mkdirSync(corpus, { recursive: true });
  let failed = 0;
  for (const r of m.repos) {
    if (!r.url || (names.length && !names.includes(r.name))) continue;
    try {
      await fetchOne(r, corpus, pin);
    } catch (e) {
      failed++;
      fail((e as Error).message);
    }
  }
  if (pin) {
    await saveManifest(m);
    warn('pins rewritten — review `git diff tests/corpus/manifest.json`');
  }
  return failed ? 1 : 0;
}
