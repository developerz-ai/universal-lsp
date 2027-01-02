import { afterAll, describe, expect, it, setDefaultTimeout } from 'bun:test';
import {
  chmodSync,
  existsSync,
  mkdirSync,
  readdirSync,
  rmSync,
  symlinkSync,
  writeFileSync,
} from 'node:fs';
import { dirname, join } from 'node:path';

import { has, run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';

/**
 * install.sh against a local release server: the happy path, the refusals, and
 * the URL layout. The server is in this process, so the script is spawned async.
 */
// Each test starts dozens of processes: on a loaded machine that is over bun's five seconds.
setDefaultTimeout(60_000);

const SCRIPT = join(REPO_ROOT, 'scripts/install/install.sh');
const work = scratchDir('ulsp-install-').dir;

const os = { linux: 'linux', darwin: 'darwin' }[process.platform as string];
const arch = { x64: 'x64', arm64: 'arm64' }[process.arch as string];
const target = `${os}-${arch}`;
const asset = `ulsp-${target}.tar.gz`;

/** A release directory: the tarball plus SHA256SUMS, optionally tampered, of a `binary` in sh. */
async function release(
  name: string,
  sums: (real: string) => string,
  binary = 'echo 0.0.1',
): Promise<string> {
  const dir = join(work, name);
  const stage = join(dir, 'stage', `ulsp-${target}`, 'bin');
  mkdirSync(stage, { recursive: true });
  writeFileSync(join(stage, 'ulsp'), `#!/bin/sh\n${binary}\n`);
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

/** A PATH directory holding these commands, each a line of sh. */
function fakeCommands(commands: Record<string, string>): string {
  const dir = scratchDir('fakebin-', work).dir;
  for (const [name, body] of Object.entries(commands)) {
    writeFileSync(join(dir, name), `#!/bin/sh\n${body.replaceAll('$DIR', dir)}\n`);
    chmodSync(join(dir, name), 0o755);
  }
  return dir;
}

/** A PATH directory holding a fake `minisign`: the trusted comment it prints, its exit code. */
const fakeMinisign = (code: number, comment = 'ulsp v0.0.1 SHA256SUMS'): string =>
  fakeCommands({ minisign: `echo "$@" > "$DIR/args"; echo '${comment}'; exit ${code}` });

/** A PATH directory that makes this host look like a Mac on Apple silicon at `version`. */
const fakeMac = (version: string): string =>
  fakeCommands({
    uname: 'case "$1" in -s) echo Darwin ;; *) echo arm64 ;; esac',
    sw_vers: `echo ${version}`,
    sysctl: 'echo 0',
  });

/** What install.sh runs, but no curl: a PATH on which it takes `wget`, a line of sh. */
function onlyWget(wget: string): string {
  const dir = fakeCommands({ wget });
  const tools =
    'awk cat chmod cp cut grep gzip ls mkdir mktemp mv rm sh sha256sum shasum tar uname';
  for (const tool of [...tools.split(' '), 'sw_vers', 'sysctl']) {
    const path = Bun.which(tool);
    if (path) symlinkSync(path, join(dir, tool));
  }
  return dir;
}

async function install(
  dir: string,
  args: string[],
  pathPrefix?: string,
  extra: Record<string, string> = {},
) {
  served = dir;
  requested.length = 0;
  const prefix = join(dir, 'prefix');
  const PATH = [pathPrefix, process.env.PATH].filter(Boolean).join(':');
  const env: Record<string, string | undefined> = { ...process.env, PATH, ...extra };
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

  it('says that it updates itself where the installed one says so, and how to stop it', async () => {
    for (const [name, updates] of [
      ['updates-itself', 'automatic; no check yet'],
      ['updates-held', 'not automatic: CI is set'],
      ['updates-unknown', ''], // 1.0.0 and older
    ] as const) {
      const says = `case "$1" in daemon) echo 'updates: ${updates}'; exit 1 ;; *) echo 0.0.1 ;; esac`;
      const res = await install(await release(name, (real) => real, says), [], fakeMinisign(0));
      expect(res.code).toBe(0);
      const line = `it keeps itself up to date; to stay on 0.0.1 instead: ${res.bin} update --auto off`;
      expect(res.stdout.includes(line)).toBe(name === 'updates-itself');
      expect(res.stdout.includes('--auto')).toBe(name === 'updates-itself');
    }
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
    // By its path: the name finds nothing yet, or another one.
    expect(res.stdout).toContain(
      `next, tell your agent about it: ${res.bin} install --client claude`,
    );
    expect(res.stdout).toEndWith(`then, in a repository: ${res.bin} init\n`);
    expect(res.stdout).toContain('the release signature was not checked');
    expect(readdirSync(join(dir, 'prefix', 'bin'))).toEqual(['ulsp']);
  });

  it('shares no file with another install into the same directory', async () => {
    // Asked for its version, the first one's binary runs a whole second install.
    const again = `cd "$(dirname "$0")/.."; [ -e second ] || { : >second; sh '${SCRIPT}' --base-url '${base}' --prefix "$PWD" >&2; }`;
    const dir = await release('two-at-once', (sums) => sums, `${again}\necho 0.0.1`);
    const res = await install(dir, []);
    expect(res).toMatchObject({ code: 0 });
    expect(res.stderr.match(/installed 0\.0\.1 to/g)).toHaveLength(1);
    expect(readdirSync(dirname(res.bin))).toEqual(['ulsp']);
  });

  it('refuses a macOS older than the binary is built for, before it downloads anything', async () => {
    const dir = await release('old-mac', (real) => real);
    const refused = await install(dir, [], fakeMac('14.7.1'));
    expect(refused.code).toBe(1);
    expect(refused.stderr).toContain('macOS 14.7.1 is too old: ulsp needs macOS 15 or later');
    expect(requested).toEqual([]);
    // New enough, or not to be told: on to the download.
    for (const version of ['15.0', '26.1', '']) {
      await install(dir, [], fakeMac(version));
      expect(requested[0]).toBe('/releases/latest/download/ulsp-darwin-arm64.tar.gz');
    }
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

  it('refuses the signature of another release than the one asked for', async () => {
    const dir = await release('replayed', (real) => real);
    const res = await install(dir, ['--version', 'v0.0.2'], fakeMinisign(0));
    expect(res.code).not.toBe(0);
    expect(res.stderr).toContain("the signature of v0.0.2 is for 'ulsp v0.0.1 SHA256SUMS'");
    expect(existsSync(res.bin)).toBe(false);
  });

  it('lets no redirect leave https when the releases are on it', async () => {
    const curl = fakeCommands({ curl: 'echo "$@" >> "$DIR/args"; exit 22' });
    await install(work, ['--base-url', 'https://example.test/releases'], curl);
    expect(await Bun.file(join(curl, 'args')).text()).toContain('--proto =https --retry');
  });

  it('says what to do next, by name when the name is the ulsp it installed', async () => {
    const dir = await release('on-path', (real) => real);
    const bin = join(dir, 'prefix', 'bin');
    // An earlier directory may hold a link to it: that is the same one.
    const links = fakeCommands({});
    symlinkSync(join(bin, 'ulsp'), join(links, 'ulsp'));
    for (const path of [bin, `${links}:${bin}`]) {
      const res = await install(dir, [], `${fakeMinisign(0)}:${path}`);
      expect(res).toMatchObject({ code: 0, stderr: '' });
      expect(res.stdout).not.toContain('PATH');
      expect(res.stdout).toContain('about it: ulsp install --client claude (ulsp install --help');
      expect(res.stdout).toEndWith('then, in a repository: ulsp init\n');
    }
  });

  it('warns that another ulsp is earlier on PATH, naming both', async () => {
    const dir = await release('shadowed', (real) => real);
    const bin = join(dir, 'prefix', 'bin');
    const older = fakeCommands({ ulsp: 'echo 0.0.0' });
    const res = await install(dir, [], `${fakeMinisign(0)}:${older}:${bin}`);
    expect(res.code).toBe(0);
    expect(res.stderr).toContain(`'ulsp' runs ${older}/ulsp, which is before ${bin}/ulsp on PATH`);
    expect(res.stdout).toContain(`about it: ${bin}/ulsp install --client claude`);
  });

  it.each(['wget', 'busybox wget'])('downloads with %s where there is no curl', async (wget) => {
    const [tool = '', ...applet] = wget.split(' ');
    const path = Bun.which(tool);
    if (!path) {
      console.warn(`install.test: no ${tool}; install.sh is not run with it (CI has it)`);
      return;
    }
    const dir = await release(`with-${tool}`, (real) => real);
    const PATH = onlyWget(`exec ${[path, ...applet].join(' ')} "$@"`);
    const res = await install(dir, [], undefined, { PATH });
    expect(res).toMatchObject({ code: 0, stderr: '' });
    expect(res.stdout).toContain(`installed 0.0.1 to ${res.bin}`);
    // And what it says when a download fails is not lost.
    const missing = await install(work, [], undefined, { PATH });
    expect(missing.code).toBe(1);
    expect(missing.stderr).toMatch(/404[\s\S]*download failed: /);
  });

  it.skipIf(!Bun.which('openssl') || !Bun.which('wget'))(
    'takes no download wget was redirected to http for',
    async () => {
      const dir = await release('downgraded', (real) => real);
      const [key, cert] = [join(work, 'key.pem'), join(work, 'cert.pem')];
      const request = 'req -x509 -newkey rsa:2048 -nodes -days 2 -subj /CN=127.0.0.1';
      const names = ['-addext', 'subjectAltName=IP:127.0.0.1', '-keyout', key, '-out', cert];
      expect((await run(['openssl', ...request.split(' '), ...names])).code).toBe(0);
      const tls = { key: Bun.file(key), cert: Bun.file(cert) };
      let to = '';
      const secure = Bun.serve({
        port: 0,
        hostname: '127.0.0.1',
        tls,
        fetch: (req) => {
          const { pathname } = new URL(req.url);
          if (to && !pathname.startsWith('/there')) {
            return Response.redirect(`${to}/there${pathname}`, 302);
          }
          return new Response(Bun.file(join(dir, pathname.split('/').at(-1) ?? '')));
        },
      });
      const here = `https://127.0.0.1:${secure.port}`;
      // Not SSL_CERT_FILE: a wget with GnuTLS (Ubuntu 26.04) does not read it.
      const PATH = onlyWget(`exec ${Bun.which('wget')} --ca-certificate=${cert} "$@"`);
      const from = () => install(dir, ['--base-url', here], undefined, { PATH });
      try {
        to = here;
        expect(await from()).toMatchObject({ code: 0, stderr: '' });
        rmSync(join(dir, 'prefix'), { recursive: true });
        to = `http://127.0.0.1:${server.port}`;
        const res = await from();
        expect(res.code).toBe(1);
        expect(res.stderr).toContain(`${asset} redirects from https to http`);
        expect(existsSync(res.bin)).toBe(false);
      } finally {
        secure.stop(true);
      }
    },
  );

  // What Wget2 2.3.0 does: nothing on stderr, a redirect it may not follow is no failure.
  it('has wget2 stay on https, and takes no wget that hides where it went', async () => {
    const wget2 = onlyWget(
      `case "$1" in --version) echo 'GNU Wget2 2.3.0 - multithreaded downloader'; exit ;; esac
      echo "$@" >> "$DIR/args"
      echo "URL 'http://elsewhere.test/x' not followed (https-only requested)"`,
    );
    const secure = ['--base-url', 'https://example.test/releases'];
    const res = await install(work, secure, undefined, { PATH: wget2 });
    expect(await Bun.file(join(wget2, 'args')).text()).toMatch(/^-S --https-only -O \S+ https:/);
    expect(res.code).toBe(1);
    expect(res.stderr).toContain(`${asset} redirects from https to http`);

    const silent = onlyWget('while [ $# -gt 1 ]; do [ "$1" = -O ] && echo x > "$2"; shift; done');
    const hidden = await install(work, secure, undefined, { PATH: silent });
    expect(hidden.code).toBe(1);
    expect(hidden.stderr).toContain('does not say where a download came from; install curl');
  });

  // `curl | sh` runs what has arrived. Cut anywhere, it must do nothing at all, and say so.
  it('does nothing when its own download was cut short', async () => {
    const dir = await release('cut', (real) => real);
    const whole = await Bun.file(SCRIPT).text();
    for (const at of [whole.lastIndexOf('}'), whole.indexOf('chmod 755')]) {
      const cut = join(work, `cut-${at}.sh`);
      writeFileSync(cut, whole.slice(0, at));
      requested.length = 0;
      served = dir;
      const prefix = join(work, `cut-prefix-${at}`);
      const proc = Bun.spawn(['sh', cut, '--base-url', base, '--prefix', prefix], {
        stdout: 'ignore',
        stderr: 'ignore',
      });
      expect(await proc.exited).not.toBe(0);
      expect(requested).toEqual([]);
      expect(existsSync(prefix)).toBe(false);
    }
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

  // A CPU without x86-64-v2 kills it (132, SIGILL); an old macOS cannot load it; and one that
  // starts and says nothing is no ulsp.
  it.each([
    ['exit 132', 'exit 132: this CPU lacks x86-64-v2, or another instruction the release needs'],
    ['echo "dyld: Symbol not found" >&2; exit 134', 'exit 134'],
    ['exit 0', 'exit 0 and printed no version'],
  ])('keeps the ulsp that works when the new one cannot run: %s', async (binary, reason) => {
    const dir = await release(`cannot-run-${binary.length}`, (real) => real, binary);
    const bin = join(dir, 'prefix', 'bin');
    mkdirSync(bin, { recursive: true });
    writeFileSync(join(bin, 'ulsp'), 'the one that works');
    const res = await install(dir, [], fakeMinisign(0));
    expect(res.code).toBe(1);
    expect(res.stderr).toContain(`does not run here (${reason}`);
    expect(res.stderr).toContain(`nothing in ${bin} was changed`);
    expect(res.stdout).not.toContain('installed');
    expect(await Bun.file(join(bin, 'ulsp')).text()).toBe('the one that works');
    expect(readdirSync(bin)).toEqual(['ulsp']);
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

// PowerShell runs on Linux too, and CI's runners have it: a `.exe` that is a line of sh stands
// for the binary. Where it is missing this says so, as the shellcheck test does.
const hasPwsh = (await has('pwsh')) && (await has('zip'));
if (!hasPwsh) console.warn('install.test: no pwsh and zip; install.ps1 is not run (CI has them)');

describe.skipIf(!hasPwsh)('install.ps1', () => {
  const zip = 'ulsp-windows-x64.zip';

  /** Runs it against a release of `binary`, over a prefix that holds a working ulsp.exe. */
  async function installPs(name: string, binary: string, path = '') {
    const dir = join(work, name);
    const stage = join(dir, 'ulsp-windows-x64', 'bin');
    const bin = join(dir, 'prefix', 'bin');
    for (const path of [stage, bin]) mkdirSync(path, { recursive: true });
    writeFileSync(join(stage, 'ulsp.exe'), `#!/bin/sh\n${binary}\n`);
    chmodSync(join(stage, 'ulsp.exe'), 0o755);
    expect((await run(['zip', '-qr', zip, 'ulsp-windows-x64'], dir)).code).toBe(0);
    const bytes = await Bun.file(join(dir, zip)).arrayBuffer();
    const hash = new Bun.CryptoHasher('sha256').update(bytes).digest('hex');
    writeFileSync(join(dir, 'SHA256SUMS'), `${hash}  ${zip}\n`);
    writeFileSync(join(bin, 'ulsp.exe'), 'the one that works');
    served = dir;
    const script = join(REPO_ROOT, 'scripts/install/install.ps1');
    const args = ['-BaseUrl', base, '-Prefix', join(dir, 'prefix')];
    const res = await run(
      ['pwsh', '-NoProfile', '-NonInteractive', '-File', script, ...args],
      undefined,
      {
        ...process.env,
        PATH: [path, process.env.PATH].filter(Boolean).join(':'),
        NO_COLOR: '1',
        POWERSHELL_TELEMETRY_OPTOUT: '1',
      },
    );
    const kept = await Bun.file(join(bin, 'ulsp.exe')).text();
    return { ...res, kept, files: readdirSync(bin), exe: join(bin, 'ulsp.exe') };
  }

  it('installs a binary that prints its version', async () => {
    const res = await installPs('ps-ok', 'echo 0.0.1');
    expect(res.stderr).toBe('');
    expect(res.stdout).toContain('installed 0.0.1 to ');
    expect(res.stdout).toContain(`tell your agent about it: ${res.exe} install --client claude`);
    expect(res.stdout).toEndWith(`then, in a repository: ${res.exe} init\n`);
    expect(res).toMatchObject({ code: 0, kept: '#!/bin/sh\necho 0.0.1\n', files: ['ulsp.exe'] });
  });

  it('says that it updates itself where the installed one says so', async () => {
    const res = await installPs(
      'ps-updates',
      `case "$1" in daemon) echo 'updates: automatic; no check yet'; exit 1 ;; *) echo 0.0.1 ;; esac`,
    );
    expect(res.stderr).toBe('');
    expect(res.stdout).toContain(
      `it keeps itself up to date; to stay on 0.0.1 instead: ${res.exe} update --auto off\n`,
    );
    expect(res.code).toBe(0);
  });

  it('warns that another ulsp is found first, naming both', async () => {
    const older = fakeCommands({ ulsp: 'echo 0.0.0' });
    const res = await installPs('ps-shadowed', 'echo 0.0.1', older);
    expect(res.code).toBe(0);
    const said = (res.stdout + res.stderr).replace(/\s+/g, ' ');
    expect(said).toContain(`'ulsp' runs ${older}/ulsp, which is before ${res.exe} on PATH`);
  });

  it('keeps the ulsp that works when the new one cannot run', async () => {
    const res = await installPs('ps-cannot-run', 'exit 29');
    // The error view wraps, each line behind a bar, and in colour on some machines.
    expect(Bun.stripANSI(res.stderr).replace(/[\s|]+/g, ' ')).toContain(
      'does not run here, exit 29 (0x0000001D)',
    );
    expect(res.stdout).not.toContain('installed');
    expect(res).toMatchObject({ code: 1, kept: 'the one that works', files: ['ulsp.exe'] });
  });
});
