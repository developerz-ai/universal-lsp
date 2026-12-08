#!/usr/bin/env bun
/**
 * The npm channel: one meta package plus one package per platform holding the binary.
 *
 *   <out>/ulsp/                   @developerz.ai/ulsp, from packages/npm/ulsp, version stamped
 *   <out>/ulsp-<platform>/        @developerz.ai/ulsp-<platform>: package.json + bin/ulsp[.exe]
 *
 * The meta package lists every platform package as an optional dependency at
 * the same version; npm installs only the one whose `os` and `cpu` match, and the
 * meta package's launcher (packages/npm/ulsp/bin/ulsp) runs it. Each binary is
 * taken from the release tarball, so npm ships exactly the bytes SHA256SUMS
 * covers. npm says `win32` where the release says `windows`.
 *
 *   bun run scripts/release/npm.ts --version 0.1.0 --dist dist --out npm
 */
import { chmodSync, cpSync, existsSync, mkdirSync, mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { TARGETS, type Target } from './package.ts';

// The npm organization the project owns is `developerz.ai` (dot), not the GitHub
// org's `developerz-ai` (hyphen): a package under any other scope cannot be published.
export const SCOPE = '@developerz.ai';
export const META = `${SCOPE}/ulsp`;

/** Release target → npm `os`/`cpu`, which also name the platform package. */
export const NPM_PLATFORMS: Record<Target, { os: string; cpu: string }> = {
  'linux-x64': { os: 'linux', cpu: 'x64' },
  'linux-arm64': { os: 'linux', cpu: 'arm64' },
  'darwin-arm64': { os: 'darwin', cpu: 'arm64' },
  'darwin-x64': { os: 'darwin', cpu: 'x64' },
  'windows-x64': { os: 'win32', cpu: 'x64' },
};

export const platformPackage = (target: Target): string =>
  `${SCOPE}/ulsp-${NPM_PLATFORMS[target].os}-${NPM_PLATFORMS[target].cpu}`;

const REPOSITORY = {
  type: 'git',
  url: 'git+https://github.com/developerz-ai/universal-lsp.git',
};

export interface NpmInput {
  version: string;
  /** Directory holding the release tarballs `ulsp-<target>.tar.gz`. */
  dist: string;
  out: string;
  root?: string;
}

/** Writes the meta package and every platform package; returns their directories. */
export async function buildNpmPackages(input: NpmInput): Promise<string[]> {
  const root = input.root ?? REPO_ROOT;
  if (!/^\d+\.\d+\.\d+$/.test(input.version)) {
    throw new Error(`npm: --version '${input.version}' is not X.Y.Z (pass the tag without its v)`);
  }
  for (const target of TARGETS) {
    const tarball = join(input.dist, `ulsp-${target}.tar.gz`);
    if (!existsSync(tarball)) {
      throw new Error(`npm: no ${tarball} — every platform package needs its release tarball`);
    }
  }

  const metaSrc = join(root, 'packages/npm/ulsp');
  const meta = await Bun.file(join(metaSrc, 'package.json')).json();
  const expected = TARGETS.map(platformPackage).sort();
  const listed = Object.keys(meta.optionalDependencies ?? {}).sort();
  if (JSON.stringify(listed) !== JSON.stringify(expected)) {
    throw new Error(
      `npm: packages/npm/ulsp/package.json optionalDependencies are [${listed.join(', ')}] but the ` +
        `release targets make [${expected.join(', ')}] — list exactly those`,
    );
  }

  const out = resolve(input.out);
  const dirs: string[] = [];
  const scratch = mkdtempSync(join(tmpdir(), 'ulsp-npm-'));
  try {
    for (const target of TARGETS) {
      const { os, cpu } = NPM_PLATFORMS[target];
      const exe = target.startsWith('windows-') ? 'ulsp.exe' : 'ulsp';
      const member = `ulsp-${target}/bin/${exe}`;
      const tarball = resolve(input.dist, `ulsp-${target}.tar.gz`);
      const res = await run(['tar', '-xzf', tarball, member], scratch);
      if (res.code !== 0 || !existsSync(join(scratch, member))) {
        throw new Error(`npm: ${tarball} holds no ${member}: ${res.stderr.trim()}`);
      }

      const dir = join(out, `ulsp-${os}-${cpu}`);
      rmSync(dir, { recursive: true, force: true });
      mkdirSync(join(dir, 'bin'), { recursive: true });
      cpSync(join(scratch, member), join(dir, 'bin', exe));
      chmodSync(join(dir, 'bin', exe), 0o755);
      cpSync(join(root, 'LICENSE'), join(dir, 'LICENSE'));
      const manifest = {
        name: platformPackage(target),
        version: input.version,
        description: `The ulsp binary for ${os}-${cpu}. Install ${META}, not this.`,
        license: meta.license,
        repository: REPOSITORY,
        os: [os],
        cpu: [cpu],
        files: [`bin/${exe}`],
        preferUnplugged: true,
      };
      await Bun.write(join(dir, 'package.json'), `${JSON.stringify(manifest, null, 2)}\n`);
      dirs.push(dir);
    }
  } finally {
    rmSync(scratch, { recursive: true, force: true });
  }

  const metaOut = join(out, 'ulsp');
  rmSync(metaOut, { recursive: true, force: true });
  mkdirSync(join(metaOut, 'bin'), { recursive: true });
  cpSync(join(metaSrc, 'bin', 'ulsp'), join(metaOut, 'bin', 'ulsp'));
  chmodSync(join(metaOut, 'bin', 'ulsp'), 0o755);
  cpSync(join(root, 'LICENSE'), join(metaOut, 'LICENSE'));
  meta.version = input.version;
  for (const name of listed) meta.optionalDependencies[name] = input.version;
  await Bun.write(join(metaOut, 'package.json'), `${JSON.stringify(meta, null, 2)}\n`);
  return [metaOut, ...dirs];
}

if (import.meta.main) {
  const arg = (flag: string): string => {
    const at = process.argv.indexOf(flag);
    const value = at === -1 ? undefined : process.argv[at + 1];
    if (!value) throw new Error(`npm: ${flag} <value> is required`);
    return value;
  };
  const dirs = await buildNpmPackages({
    version: arg('--version'),
    dist: arg('--dist'),
    out: arg('--out'),
  });
  for (const dir of dirs) console.log(dir);
}
