#!/usr/bin/env bun
/**
 * Fetch vendored dependencies at their pin into third_party/<name>/.
 *
 *   bun run scripts/vendor/sync.ts [--pin] [name...]
 *
 * DEV-TIME ONLY. The build never fetches: everything it compiles is committed,
 * so `bin/setup` on an offline box works. This script is how a human or agent
 * bumps a pin — edit the row's `tag`/`url`, run with `--pin`, review the diff.
 *
 * Without `--pin` the fetched commit (git) or archive sha256 (tarball) must equal
 * the manifest's; a moved tag fails loudly instead of silently changing code.
 * With `--pin` the resolved value is written back into the manifest. A git row with
 * an `archive` is fetched as that snapshot (pinned by `sha256`), not by cloning
 * `tag`: the way to vendor a commit no tag names.
 */
import { cpSync, existsSync, mkdirSync, mkdtempSync, readdirSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { fail, ok, step } from '../lib/log.ts';
import { type Dependency, isTarball, loadManifest, MANIFEST } from './manifest.ts';

class SyncError extends Error {}

async function must(argv: string[], cwd?: string): Promise<string> {
  const res = await run(argv, cwd);
  if (res.code !== 0) {
    throw new SyncError(`\`${argv.join(' ')}\` exited ${res.code}: ${res.stderr.trim()}`);
  }
  return res.stdout.trim();
}

function checkPin(dep: Dependency, field: 'commit' | 'sha256', got: string, pin: boolean) {
  if (pin) {
    dep[field] = got;
    return;
  }
  if (dep[field] !== got) {
    throw new SyncError(
      `${dep.name}: upstream ${field} is ${got}, manifest pins ${dep[field] || '(empty)'}. ` +
        'The tag moved or the pin was never set — re-run with --pin after reviewing upstream.',
    );
  }
}

/** Returns the directory holding the upstream tree. */
async function fetchUpstream(dep: Dependency, work: string, pin: boolean): Promise<string> {
  const tarball = dep.archive ?? (isTarball(dep) ? dep.url : undefined);
  if (tarball) {
    const archive = join(work, 'archive');
    await must(['curl', '-fsSL', '-o', archive, tarball]);
    const hasher = new Bun.CryptoHasher('sha256');
    hasher.update(await Bun.file(archive).arrayBuffer());
    checkPin(dep, 'sha256', hasher.digest('hex'), pin);
    const out = join(work, 'x');
    mkdirSync(out);
    // `-xf` lets tar pick gzip or bzip2 from the archive's own header.
    await must(['tar', '-xf', archive, '-C', out]);
    const top = readdirSync(out);
    if (top.length !== 1) throw new SyncError(`${dep.name}: archive has ${top.length} top dirs`);
    return join(out, top[0] as string);
  }
  if (!dep.tag) throw new SyncError(`${dep.name}: git row has no tag`);
  const src = join(work, 'src');
  await must(['git', 'clone', '--quiet', '--depth', '1', '--branch', dep.tag, dep.url, src]);
  checkPin(dep, 'commit', await must(['git', 'rev-parse', 'HEAD'], src), pin);
  return src;
}

async function writeLicense(dep: Dependency, upstream: string, dest: string) {
  const lic = dep.license;
  if (typeof lic === 'string') {
    if (!existsSync(join(upstream, lic))) throw new SyncError(`${dep.name}: no ${lic} upstream`);
    cpSync(join(upstream, lic), join(dest, 'LICENSE'));
    return;
  }
  const text = await Bun.file(join(upstream, lic.extract)).text();
  const start = text.indexOf(lic.from);
  const end = text.indexOf(lic.to, start);
  if (start < 0 || end < 0) {
    throw new SyncError(`${dep.name}: license markers not found in ${lic.extract}`);
  }
  const block = text
    .slice(start, end + lic.to.length)
    .split('\n')
    .map((l) => l.replace(/^\s*\*\s?/, ''))
    .join('\n');
  await Bun.write(join(dest, 'LICENSE'), `${block}\n`);
}

async function sync(dep: Dependency, pin: boolean) {
  const work = mkdtempSync(join(tmpdir(), `ulsp-vendor-${dep.name}-`));
  try {
    const upstream = await fetchUpstream(dep, work, pin);
    const dest = join(REPO_ROOT, dep.path);
    rmSync(dest, { recursive: true, force: true });
    mkdirSync(dest, { recursive: true });
    for (const kept of dep.keep) {
      const from = join(upstream, kept);
      if (!existsSync(from)) throw new SyncError(`${dep.name}: kept path ${kept} not upstream`);
      mkdirSync(dirname(join(dest, kept)), { recursive: true });
      cpSync(from, join(dest, kept), { recursive: true });
    }
    for (const dropped of dep.drop ?? []) rmSync(join(dest, dropped), { recursive: true });
    await writeLicense(dep, upstream, dest);
    ok(`${dep.name} → ${dep.path} @ ${dep.commit ?? dep.sha256}`);
  } finally {
    rmSync(work, { recursive: true, force: true });
  }
}

const args = process.argv.slice(2);
const pin = args.includes('--pin');
const names = args.filter((a) => !a.startsWith('--'));

const manifest = await loadManifest(REPO_ROOT);
const known = new Set(manifest.dependencies.map((d) => d.name));
const unknown = names.filter((n) => !known.has(n));
if (unknown.length) {
  fail(`unknown dependency ${unknown.join(', ')} — names come from ${MANIFEST}`);
  process.exit(2);
}

const selected = manifest.dependencies.filter((d) => !names.length || names.includes(d.name));
step(`vendor sync (${selected.length} dependencies${pin ? ', pinning' : ''})`);
try {
  for (const dep of selected) {
    await sync(dep, pin);
    // Per dependency, so a later failure keeps the pins already resolved.
    if (pin) await Bun.write(`${REPO_ROOT}/${MANIFEST}`, `${JSON.stringify(manifest, null, 2)}\n`);
  }
} catch (e) {
  if (!(e instanceof SyncError)) throw e;
  fail(e.message);
  process.exit(1);
}
