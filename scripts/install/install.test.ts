import { afterAll, describe, expect, it } from 'bun:test';
import { chmodSync, existsSync, mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { has, run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';

/**
 * install.sh against a local release server: the happy path, the refusals, and
 * the URL layout. The server is in this process, so the script is spawned async.
 */
const SCRIPT = join(REPO_ROOT, 'scripts/install/install.sh');
const work = mkdtempSync(join(tmpdir(), 'ulsp-install-'));

const os = { linux: 'linux', darwin: 'darwin' }[process.platform as string];
const arch = { x64: 'x64', arm64: 'arm64' }[process.arch as string];
const target = `${os}-${arch}`;
const asset = `ulsp-${target}.tar.gz`;

/** A release directory: the tarball plus SHA256SUMS, optionally tampered. */
async function release(name: string, sums: (real: string) => string): Promise<string> {
  const dir = join(work, name);
  const stage = join(dir, 'stage', `ulsp-${target}`, 'bin');
  mkdirSync(stage, { recursive: true });
  writeFileSync(join(stage, 'ulsp'), '#!/bin/sh\necho 0.0.1\n');
  chmodSync(join(stage, 'ulsp'), 0o755);
  const tar = await run(['tar', '-czf', join(dir, asset), `ulsp-${target}`], join(dir, 'stage'));
  expect(tar.code).toBe(0);
  const hash = new Bun.CryptoHasher('sha256')
    .update(await Bun.file(join(dir, asset)).arrayBuffer())
    .digest('hex');
  writeFileSync(
    join(dir, 'SHA256SUMS'),
    sums(`${hash}  ${asset}\n${'0'.repeat(64)}  other.tar.gz\n`),
  );
  writeFileSync(join(dir, 'SHA256SUMS.minisig'), 'signature');
  return dir;
}

const requested: string[] = [];
let served = '';
const server = Bun.serve({
  port: 0,
  hostname: '127.0.0.1',
  fetch(req) {
    const path = new URL(req.url).pathname;
    requested.push(path);
    const file = Bun.file(join(served, path.split('/').at(-1) ?? ''));
    return file.size > 0 ? new Response(file) : new Response('not found', { status: 404 });
  },
});
afterAll(() => {
  server.stop(true);
  rmSync(work, { recursive: true, force: true });
});
const base = `http://127.0.0.1:${server.port}/releases`;

/** A PATH directory holding a fake `minisign` that exits with `code`. */
function fakeMinisign(code: number): string {
  const dir = mkdtempSync(join(work, 'fakebin-'));
  writeFileSync(join(dir, 'minisign'), `#!/bin/sh\necho "$@" > "${dir}/args"\nexit ${code}\n`);
  chmodSync(join(dir, 'minisign'), 0o755);
  return dir;
}

async function install(dir: string, args: string[], pathPrefix?: string) {
  served = dir;
  requested.length = 0;
  const prefix = join(dir, 'prefix');
  const env = { ...process.env, PATH: [pathPrefix, process.env.PATH].filter(Boolean).join(':') };
  delete env.ULSP_INSTALL_BASE_URL;
  const proc = Bun.spawn(['sh', SCRIPT, '--base-url', base, '--prefix', prefix, ...args], {
    env,
    stdout: 'pipe',
    stderr: 'pipe',
  });
  const [stdout, stderr] = await Promise.all([
    new Response(proc.stdout).text(),
    new Response(proc.stderr).text(),
  ]);
  return { code: await proc.exited, stdout, stderr, bin: join(prefix, 'bin', 'ulsp') };
}

const hostHasMinisign = await has('minisign');

describe('install.sh', () => {
  it('is shellcheck clean', async () => {
    if (!(await has('shellcheck'))) {
      console.warn('install.test: shellcheck is not installed; skipping the lint (CI has it)');
      return;
    }
    const res = await run(['shellcheck', SCRIPT]);
    expect(res.stdout + res.stderr).toBe('');
    expect(res.code).toBe(0);
  });

  it('embeds the release public key from packaging/minisign.pub', async () => {
    const pub = (await Bun.file(join(REPO_ROOT, 'packaging/minisign.pub')).text())
      .split('\n')
      .filter((line) => line && !line.startsWith('untrusted comment:'));
    const script = await Bun.file(SCRIPT).text();
    expect(script.match(/^MINISIGN_PUBKEY='([^']+)'$/m)?.[1]).toBe(pub[0] as string);
  });

  it.skipIf(hostHasMinisign)('installs the latest release into --prefix/bin', async () => {
    const dir = await release('latest', (real) => real);
    const res = await install(dir, []);
    expect(res.stderr).toBe('');
    expect(res.code).toBe(0);
    expect(requested).toEqual([
      `/releases/latest/download/${asset}`,
      '/releases/latest/download/SHA256SUMS',
    ]);
    const ran = await run([res.bin]);
    expect(ran).toMatchObject({ code: 0, stdout: '0.0.1\n' });
    expect(res.stdout).toContain(`installed 0.0.1 to ${res.bin}`);
    expect(res.stdout).toContain('is not on PATH');
    expect(existsSync(join(dir, 'prefix', 'bin', '.ulsp.new'))).toBe(false);
  });

  it('uses the pinned tag layout for --version, with or without the v', async () => {
    const dir = await release('pinned', (real) => real);
    for (const version of ['v0.0.1', '0.0.1']) {
      const res = await install(dir, ['--version', version], fakeMinisign(0));
      expect(res.code).toBe(0);
      expect(requested).toEqual([
        `/releases/download/v0.0.1/${asset}`,
        '/releases/download/v0.0.1/SHA256SUMS',
        '/releases/download/v0.0.1/SHA256SUMS.minisig',
      ]);
    }
  });

  it('verifies SHA256SUMS with minisign and the embedded key when minisign is on PATH', async () => {
    const dir = await release('signed', (real) => real);
    const ok = fakeMinisign(0);
    expect((await install(dir, [], ok)).code).toBe(0);
    const args = await Bun.file(join(ok, 'args')).text();
    expect(args).toContain('-P RWTT4h6T+2/P1umIsP0FYzdNHNibCOjOfTdOhGl4h0Kx9SFWLoQavYdB');
    expect(args).toMatch(/-m \S+\/SHA256SUMS -x \S+\/SHA256SUMS\.minisig/);

    const bad = await release('badsig', (real) => real);
    const res = await install(bad, [], fakeMinisign(1));
    expect(res.code).not.toBe(0);
    expect(res.stderr).toContain('not signed by the ulsp release key');
    expect(existsSync(res.bin)).toBe(false);
  });

  it('refuses a tampered checksum and installs nothing', async () => {
    const dir = await release('tampered', (real) =>
      real.replace(/^[0-9a-f]/, (c) => (c === 'a' ? 'b' : 'a')),
    );
    const res = await install(dir, [], fakeMinisign(0));
    expect(res.code).not.toBe(0);
    expect(res.stderr).toContain('checksum mismatch');
    expect(existsSync(res.bin)).toBe(false);
  });

  it('refuses when SHA256SUMS has no line for the asset', async () => {
    const dir = await release('missing', (real) => real.split('\n').slice(1).join('\n'));
    const res = await install(dir, [], fakeMinisign(0));
    expect(res.code).not.toBe(0);
    expect(res.stderr).toContain(`SHA256SUMS has no line for ${asset}`);
    expect(existsSync(res.bin)).toBe(false);
  });

  it('names an unknown argument', async () => {
    const res = await install(work, ['--frobnicate']);
    expect(res.code).not.toBe(0);
    expect(res.stderr).toContain("unknown argument '--frobnicate'");
  });
});
