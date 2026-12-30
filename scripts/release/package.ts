#!/usr/bin/env bun
/**
 * Lay out and archive one release target.
 *
 *   ulsp-<target>.tar.gz          ulsp-<target>/bin/ulsp[.exe]
 *                                 ulsp-<target>/LICENSE
 *                                 ulsp-<target>/licenses/<dependency>.txt
 *   ulsp-<target>-debug.tar.gz    ulsp-<target>-debug/<the symbols file or bundle>
 *
 * The layout is a contract: installers run `tar --strip-components=1` and expect
 * `bin/ulsp`. A tarball with no binary in it must never be produced, so every
 * input is checked before anything is written.
 *
 *   bun run scripts/release/package.ts --target linux-x64 \
 *     --binary out/ulsp --debug out/ulsp.debug --licenses out/licenses --out dist
 *
 * `--licenses` is the build tree's `licenses/` directory: CMake writes one
 * `<dependency>.txt` per third_party/manifest.json row from the archive it compiled
 * (cmake/ThirdParty.cmake), so the notices are the built code's own.
 */
import { chmodSync, cpSync, existsSync, mkdirSync, readFileSync, rmSync, statSync } from 'node:fs';
import { basename, join, resolve } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { loadManifest } from '../vendor/manifest.ts';
import { THREAD_STACK, threadStack } from './thread-stack.ts';

export const TARGETS = [
  'linux-x64',
  'linux-arm64',
  'darwin-arm64',
  'darwin-x64',
  'windows-x64',
] as const;
export type Target = (typeof TARGETS)[number];

export interface PackageInput {
  target: string;
  /** The stripped executable. */
  binary: string;
  /** The separate symbols: a file (`ulsp.debug`, `ulsp.pdb`) or a bundle directory (`ulsp.dSYM`). */
  debug: string;
  /** The build's `licenses/` directory: `<dependency>.txt` per manifest row. */
  licenses: string;
  /** Directory the two archives are written to. */
  out: string;
  root?: string;
}

async function tar(cwd: string, archive: string, dir: string): Promise<void> {
  const res = await run(['tar', '-czf', archive, dir], cwd);
  if (res.code !== 0) throw new Error(`package: tar ${archive} exited ${res.code}: ${res.stderr}`);
}

/** Writes both archives and returns their paths. */
export async function packageTarget(input: PackageInput): Promise<string[]> {
  const root = input.root ?? REPO_ROOT;
  if (!(TARGETS as readonly string[]).includes(input.target)) {
    throw new Error(`package: unknown target '${input.target}' — one of ${TARGETS.join(', ')}`);
  }
  if (!existsSync(input.binary) || !statSync(input.binary).isFile()) {
    throw new Error(`package: no binary at ${input.binary} — the build did not produce one`);
  }
  if (statSync(input.binary).size === 0) {
    throw new Error(`package: ${input.binary} is empty`);
  }
  if (input.target.startsWith('linux-')) {
    const stack = threadStack(readFileSync(input.binary));
    if (stack < THREAD_STACK) {
      throw new Error(
        `package: the threads of ${input.binary} get ${stack} bytes of stack, not ${THREAD_STACK}: ` +
          'less than a walk over nested code may take — see -z stack-size in cmake/ReleaseStatic.cmake',
      );
    }
  }
  if (!existsSync(input.debug)) {
    throw new Error(`package: no debug symbols at ${input.debug} — the build did not split them`);
  }

  const out = resolve(input.out);
  const name = `ulsp-${input.target}`;
  const stage = join(out, name);
  const debugStage = join(out, `${name}-debug`);
  for (const dir of [stage, debugStage]) rmSync(dir, { recursive: true, force: true });
  mkdirSync(join(stage, 'bin'), { recursive: true });
  mkdirSync(join(stage, 'licenses'), { recursive: true });
  mkdirSync(debugStage, { recursive: true });

  const exe = join(stage, 'bin', input.target.startsWith('windows-') ? 'ulsp.exe' : 'ulsp');
  cpSync(input.binary, exe);
  chmodSync(exe, 0o755);
  cpSync(join(root, 'LICENSE'), join(stage, 'LICENSE'));

  // The binary statically contains every third-party dependency; their notices ship with it.
  const { dependencies } = await loadManifest(root);
  for (const dep of dependencies) {
    const notice = join(input.licenses, `${dep.name}.txt`);
    if (!existsSync(notice) || statSync(notice).size === 0) {
      throw new Error(
        `package: no license notice for '${dep.name}' at ${notice} — pass the --licenses ` +
          'directory of the build tree that produced the binary',
      );
    }
    cpSync(notice, join(stage, 'licenses', `${dep.name}.txt`));
  }

  cpSync(input.debug, join(debugStage, basename(input.debug)), { recursive: true });

  await tar(out, `${name}.tar.gz`, name);
  await tar(out, `${name}-debug.tar.gz`, `${name}-debug`);
  for (const dir of [stage, debugStage]) rmSync(dir, { recursive: true, force: true });
  return [join(out, `${name}.tar.gz`), join(out, `${name}-debug.tar.gz`)];
}

if (import.meta.main) {
  const arg = (flag: string): string => {
    const at = process.argv.indexOf(flag);
    const value = at === -1 ? undefined : process.argv[at + 1];
    if (!value) throw new Error(`package: ${flag} <value> is required`);
    return value;
  };
  const archives = await packageTarget({
    target: arg('--target'),
    binary: arg('--binary'),
    debug: arg('--debug'),
    licenses: arg('--licenses'),
    out: arg('--out'),
  });
  for (const archive of archives) console.log(archive);
}
