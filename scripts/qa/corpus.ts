/**
 * `bin/qa corpus [list | fetch [--pin] [name...]]`
 *
 * fetch: downloads each pinned tarball into the corpus cache (~/.cache/ulsp-corpus),
 * checks its sha256 against the manifest, extracts it once. `--pin` resolves the tag
 * to a commit, refreshes the cached tree and records commit + sha256 instead.
 * Local rows are never fetched and never written to: QA copies them on read.
 */
import { Database, SQLiteError } from 'bun:sqlite';
import {
  existsSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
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
  const root = readyCheckout(fetchedDir(corpusDir(), r));
  if (root === undefined) {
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

/** Resolve a pin once. Existing consumers can keep using that generation after a repin. */
export function activeCheckout(pinDir: string): string {
  const publications = join(dirname(pinDir), '.publish');
  const pointer = join(publications, `${basename(pinDir)}.current`);
  let generation: string;
  try {
    generation = readFileSync(pointer, 'utf8').trim();
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code === 'ENOENT') return pinDir;
    throw error;
  }
  if (!/^gen-[A-Za-z0-9]+$/.test(generation))
    throw new QaError(`invalid corpus generation recorded in ${pointer}`);
  return join(publications, generation, 'tree');
}

function pinMarker(pinDir: string): string {
  return `${basename(pinDir)}\n`;
}

function readyCheckout(pinDir: string): string | undefined {
  const root = activeCheckout(pinDir);
  try {
    if (readFileSync(join(root, '.complete'), 'utf8') === pinMarker(pinDir)) return root;
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code !== 'ENOENT') throw error;
  }
  return undefined;
}

async function withCorpusLock(dest: string, operation: () => Promise<void>): Promise<void> {
  const publications = join(dirname(dest), '.publish');
  mkdirSync(publications, { recursive: true });
  // Poll asynchronously so another fetch in this process can finish its download.
  // SQLite releases the lock if the publisher exits before committing.
  using lock = new Database(join(publications, `${basename(dest)}.sqlite`));
  while (true) {
    try {
      lock.run('BEGIN IMMEDIATE');
      break;
    } catch (error) {
      if (!(error instanceof SQLiteError) || error.code !== 'SQLITE_BUSY') throw error;
      await Bun.sleep(50);
    }
  }
  await operation();
  lock.run('COMMIT');
}

function publishCorpus(partial: string, dest: string, staging: string): void {
  const publications = join(dirname(dest), '.publish');
  const generation = mkdtempSync(join(publications, 'gen-'));
  const next = join(staging, 'current');
  try {
    renameSync(partial, join(generation, 'tree'));
    writeFileSync(next, `${basename(generation)}\n`, { flag: 'wx' });
    renameSync(next, join(publications, `${basename(dest)}.current`));
  } catch (error) {
    rmSync(generation, { recursive: true, force: true });
    throw error;
  }
}

export async function fetchOne(
  r: CorpusRepo,
  corpus: string,
  pin: boolean,
  download = downloadArchive,
): Promise<void> {
  if (!r.url || !r.tag) return;
  let commit = r.commit;
  if (pin) {
    const ls = await must([
      'git',
      'ls-remote',
      r.url,
      `refs/tags/${r.tag}`,
      `refs/tags/${r.tag}^{}`,
    ]);
    const pinnedCommit = peeledCommit(ls, r.tag);
    if (!pinnedCommit) throw new QaError(`${r.name}: tag ${r.tag} not found at ${r.url}`);
    commit = pinnedCommit;
  }
  const resolved = { ...r, commit };
  if (pin) {
    const sha256 = await fetchArchive(resolved, corpus, true, download);
    r.commit = commit;
    r.sha256 = sha256;
    return;
  }
  const dest = fetchedDir(corpus, resolved);
  const cached = readyCheckout(dest);
  if (cached !== undefined) {
    ok(`${r.name}: cached at ${cached}`);
    return;
  }
  await withCorpusLock(dest, async () => {
    const ready = readyCheckout(dest);
    if (ready !== undefined) {
      ok(`${r.name}: cached at ${ready}`);
      return;
    }
    await fetchArchive(resolved, corpus, false, download);
  });
}

async function fetchArchive(
  r: CorpusRepo,
  corpus: string,
  pin: boolean,
  download: typeof downloadArchive,
): Promise<string> {
  const staging = mkdtempSync(join(corpus, '.fetch-'));
  try {
    const archive = join(staging, 'archive.tar.gz');
    const url = tarballUrl(r);
    step(`${r.name}: ${url}`);
    await download(url, archive);
    const got = await sha256(archive);
    if (!pin && got !== r.sha256) {
      throw new QaError(
        `${r.name}: tarball sha256 ${got} ≠ pinned ${r.sha256}. GitHub re-generated the archive ` +
          'or the pin is wrong — re-run with --pin after checking the commit, never edit the hash by hand.',
      );
    }

    const dest = fetchedDir(corpus, { ...r, sha256: got });
    const publish = async () => {
      const partial = join(staging, 'tree');
      mkdirSync(partial);
      await must(['tar', '-xzf', archive, '-C', partial, '--strip-components=1']);
      writeFileSync(join(partial, '.complete'), pinMarker(dest), { flag: 'wx' });
      publishCorpus(partial, dest, staging);
    };
    if (pin) await withCorpusLock(dest, publish);
    else await publish();
    ok(`${r.name}: ${activeCheckout(dest)}`);
    return got;
  } finally {
    rmSync(staging, { recursive: true, force: true });
  }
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
