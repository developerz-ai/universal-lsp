import { afterAll, describe, expect, it } from 'bun:test';
import { chmodSync, cpSync, existsSync, mkdirSync, rmSync, statSync } from 'node:fs';
import { join } from 'node:path';

import { has, run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import { buildNpmPackages, META, NPM_PLATFORMS, platformPackage } from './npm.ts';
import { TARGETS } from './package.ts';

const work = scratchDir('ulsp-npm-test-').dir;
afterAll(() => rmSync(work, { recursive: true, force: true }));

/** A fake binary: prints its argv one per line, exits with $ULSP_FAKE_EXIT, or kills itself on `die`. */
const FAKE = `#!/bin/sh\n[ "$1" = die ] && kill -TERM $$\nprintf "%s\\n" "$@"\nexit "\${ULSP_FAKE_EXIT:-0}"\n`;

/** Release tarballs in the package.ts layout, one per target. */
async function dist(): Promise<string> {
  const dir = join(work, 'dist');
  if (existsSync(dir)) return dir;
  for (const target of TARGETS) {
    const exe = target.startsWith('windows-') ? 'ulsp.exe' : 'ulsp';
    const bin = join(dir, 'stage', `ulsp-${target}`, 'bin');
    mkdirSync(bin, { recursive: true });
    await Bun.write(join(bin, exe), FAKE);
    chmodSync(join(bin, exe), 0o755);
    const tar = await run(
      ['tar', '-czf', `../ulsp-${target}.tar.gz`, `ulsp-${target}`],
      join(dir, 'stage'),
    );
    expect(tar.code).toBe(0);
  }
  return dir;
}

describe('npm scope', () => {
  it('is the npm organization the project owns, and nothing names another', async () => {
    // npm's org is `developerz.ai`. The GitHub org's hyphenated spelling is a scope
    // nobody here owns, so a package named there cannot be published.
    expect(META).toBe('@developerz.ai/ulsp');
    const wrong = ['@developerz', 'ai/'].join('-');
    const stray = await run(['git', 'grep', '-n', '-F', wrong], REPO_ROOT);
    expect(stray.stdout.trim()).toBe('');
  });
});

describe('npx', () => {
  it('is given a tag or a version everywhere: by the bare name it may run an old copy', async () => {
    // Plans and changelogs are what was; `engine/` is what `ulsp install` writes (installer_test).
    const files = [
      '*.md',
      '*.tmpl',
      '*.json',
      ':!docs/plans',
      ':!*CHANGELOG*',
      ':!docs/changelog',
      ':!**/decisions/*',
    ];
    const bare = `npx[^\`]*${META}([^@/a-z-]|$)`;
    const found = await run(['git', 'grep', '-n', '-E', bare, '--', ...files], REPO_ROOT);
    expect(found.stdout.trim()).toBe('');
  });
});

describe('npm packages', () => {
  it('writes one platform package per target and stamps the meta package', async () => {
    const out = join(work, 'out');
    const dirs = await buildNpmPackages({ version: '1.2.3', dist: await dist(), out });
    expect(dirs.length).toBe(TARGETS.length + 1);

    const meta = await Bun.file(join(out, 'ulsp', 'package.json')).json();
    expect(meta.name).toBe(META);
    expect(meta.version).toBe('1.2.3');
    expect(meta.bin).toEqual({ ulsp: 'bin/ulsp' });
    expect(Object.values(meta.optionalDependencies)).toEqual(TARGETS.map(() => '1.2.3'));
    expect(statSync(join(out, 'ulsp', 'bin', 'ulsp')).mode & 0o111).toBe(0o111);
    // What npmjs.com shows, and what the MCP registry checks the package's owner by.
    expect(await Bun.file(join(out, 'ulsp', 'README.md')).text()).toStartWith('# ulsp\n');
    expect(meta.mcpName).toBe('io.github.developerz-ai/ulsp');

    const win = await Bun.file(join(out, 'ulsp-win32-x64', 'package.json')).json();
    expect(win).toMatchObject({
      name: '@developerz.ai/ulsp-win32-x64',
      version: '1.2.3',
      license: 'Apache-2.0',
      os: ['win32'],
      cpu: ['x64'],
      files: ['bin/ulsp.exe'],
    });
    expect(win.repository.url).toContain('developerz-ai/universal-lsp');
    expect(existsSync(join(out, 'ulsp-win32-x64', 'bin', 'ulsp.exe'))).toBe(true);
    const linux = await Bun.file(join(out, 'ulsp-linux-arm64', 'package.json')).json();
    expect(linux).toMatchObject({ os: ['linux'], cpu: ['arm64'], files: ['bin/ulsp'] });
    expect(statSync(join(out, 'ulsp-linux-arm64', 'bin', 'ulsp')).mode & 0o111).toBe(0o111);
  });

  it('the in-tree meta package lists exactly the platform packages', async () => {
    const meta = await Bun.file(join(REPO_ROOT, 'packages/npm/ulsp/package.json')).json();
    expect(Object.keys(meta.optionalDependencies).sort()).toEqual(
      TARGETS.map(platformPackage).sort(),
    );
    expect(meta.engines).toEqual({ node: '>=18' });
    const launcher = await Bun.file(join(REPO_ROOT, 'packages/npm/ulsp/bin/ulsp')).text();
    const platforms = TARGETS.map((t) => `'${NPM_PLATFORMS[t].os}-${NPM_PLATFORMS[t].cpu}'`);
    expect(launcher).toContain(`const PLATFORMS = [${platforms.join(', ')}];`);
  });

  it('refuses a bad version or a missing tarball, naming it', async () => {
    const out = join(work, 'bad');
    await expect(buildNpmPackages({ version: 'v1.2.3', dist: await dist(), out })).rejects.toThrow(
      /not X\.Y\.Z/,
    );
    await expect(
      buildNpmPackages({ version: '1.2.3', dist: join(work, 'nope'), out }),
    ).rejects.toThrow(/ulsp-linux-x64\.tar\.gz/);
  });
});

const hostPlatform = `${process.platform}-${process.arch}`;
const hostTarget = TARGETS.find(
  (t) => `${NPM_PLATFORMS[t].os}-${NPM_PLATFORMS[t].cpu}` === hostPlatform,
);
const node = await has('node');

describe.skipIf(!node || !hostTarget || process.platform === 'win32')('npm launcher', () => {
  /** node_modules with the meta package and, unless `withPlatform` is false, the host's platform package. */
  async function project(name: string, withPlatform: boolean): Promise<string> {
    const out = join(work, 'out');
    if (!existsSync(out)) await buildNpmPackages({ version: '1.2.3', dist: await dist(), out });
    const scope = join(work, name, 'node_modules', '@developerz.ai');
    mkdirSync(scope, { recursive: true });
    cpSync(join(out, 'ulsp'), join(scope, 'ulsp'), { recursive: true });
    if (withPlatform)
      cpSync(join(out, `ulsp-${hostPlatform}`), join(scope, `ulsp-${hostPlatform}`), {
        recursive: true,
      });
    return join(scope, 'ulsp', 'bin', 'ulsp');
  }

  async function launch(launcher: string, args: string[], env: Record<string, string> = {}) {
    const proc = Bun.spawn(['node', launcher, ...args], {
      env: { ...process.env, ...env },
      stdout: 'pipe',
      stderr: 'pipe',
    });
    const [stdout, stderr] = await Promise.all([
      new Response(proc.stdout).text(),
      new Response(proc.stderr).text(),
    ]);
    const code = await proc.exited;
    return { code, signal: proc.signalCode, stdout, stderr };
  }

  it('runs the platform binary with argv and forwards its exit code', async () => {
    const launcher = await project('ok', true);
    const ran = await launch(launcher, ['serve', '--mcp', 'a b']);
    expect(ran).toMatchObject({ code: 0, stdout: 'serve\n--mcp\na b\n', stderr: '' });
    expect((await launch(launcher, [], { ULSP_FAKE_EXIT: '7' })).code).toBe(7);
  });

  it('dies by the signal the binary died by', async () => {
    const ran = await launch(await project('sig', true), ['die']);
    expect(ran.signal).toBe('SIGTERM');
  });

  // Who reads it may have met ulsp in a repository's .mcp.json and never heard of it.
  const INSTALL =
    'Fix: curl -fsSL https://github.com/developerz-ai/universal-lsp/releases/latest/download/install.sh | sh';

  function expectOneLine(ran: { code: number; stdout: string; stderr: string }, problem: string) {
    expect(ran.code).toBe(1);
    expect(ran.stdout).toBe(''); // MCP clients read that
    expect(ran.stderr.trimEnd().split('\n')).toHaveLength(1);
    expect(ran.stderr).toStartWith('ulsp, the code index that agents and editors ask (https://');
    expect(ran.stderr).toContain(problem);
  }

  it('says what ulsp is and the one fix when its binary was left out', async () => {
    const ran = await launch(await project('missing', false), ['serve', '--mcp']);
    expectOneLine(
      ran,
      `the optional package @developerz.ai/ulsp-${hostPlatform}, was not installed`,
    );
    expect(ran.stderr).toEndWith(`${INSTALL}\n`);
  });

  // npm lists a version minutes before each of its servers has the file, and says nothing of an
  // optional package it did not get. npx then runs that copy for as long as the version stands.
  it('takes a copy without its binary out of the npx cache, so that the next start is a new one', async () => {
    const launcher = await project('_npx/b2052651d7535a7e', false);
    const [own, scope] = [join(launcher, '../..'), join(launcher, '../../..')];
    mkdirSync(join(scope, 'beside'));
    const ran = await launch(launcher, ['serve', '--mcp']);
    expectOneLine(ran, `npx got it without its binary, @developerz.ai/ulsp-${hostPlatform}`);
    expect(ran.stderr).toEndWith(
      `Fix: start it again, npx then gets both; or ${INSTALL.slice('Fix: '.length)}\n`,
    );
    expect(existsSync(own)).toBe(false);
    expect(existsSync(join(scope, 'beside'))).toBe(true);
  });

  it.each(['missing', '_npx/app'])('takes nothing away from a project in %s', async (name) => {
    const launcher = await project(name, false);
    const ran = await launch(launcher, []);
    expect(existsSync(launcher)).toBe(true);
    expect(ran.stderr).toContain('was not installed');
  });

  it('says the same when the binary does not run', async () => {
    const launcher = await project('broken', true);
    const binary = join(launcher, '../../..', `ulsp-${hostPlatform}`, 'bin', 'ulsp');
    chmodSync(binary, 0o644);
    const ran = await launch(launcher, ['serve', '--mcp']);
    expectOneLine(ran, `${binary} does not run (`);
    expect(ran.stderr).toEndWith(`${INSTALL}\n`);
  });

  it('names the platforms there are on another one', async () => {
    const launcher = await project('elsewhere', true);
    const preload = join(work, 'sunos.js');
    await Bun.write(preload, "Object.defineProperty(process, 'platform', { value: 'sunos' });\n");
    const ran = await launch(launcher, [], { NODE_OPTIONS: `--require ${preload}` });
    expectOneLine(ran, `no release has a binary for sunos-${process.arch}, only for linux-x64`);
    expect(ran.stderr).toContain('#build-from-source');
  });
});
