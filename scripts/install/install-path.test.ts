import { describe, expect, it } from 'bun:test';
import { join } from 'node:path';

import { has, run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';

const script = await Bun.file(join(REPO_ROOT, 'scripts/install/install.ps1')).text();

// The registry is Windows' own: install-smoke.ts runs `-AddToPath` there, in release-build.yml.
it('install.ps1 takes PATH unexpanded and writes it as the kind it was', () => {
  const code = script.replace(/^\s*#.*$/gm, '');
  expect(code).toMatch(/\.GetValue\('Path', '', 'DoNotExpandEnvironmentNames'\)/);
  expect(code).toMatch(/Set-ItemProperty .*-Name Path .*-Type \$kind/);
  // Expanded when it is read, and plain text when it is written: every %VAR% in it is gone.
  expect(code).not.toMatch(/\[Environment\]::[GS]etEnvironmentVariable\('Path'/i);
});

const hasPwsh = await has('pwsh');
if (!hasPwsh)
  console.warn('install-path.test: no pwsh; the PATH of install.ps1 is not tried (CI has it)');

// The same decisions on Linux: that part of the script alone, over a registry of two functions.
describe.skipIf(!hasPwsh)('install.ps1 -AddToPath', () => {
  const from = script.indexOf("$userPath = ''");
  const part = script.slice(from, script.indexOf('# Another ulsp', from));
  const bin = '/smoke/ulsp/bin';

  /** What the registry has of the user and of the machine, each name with its kind and its value. */
  const registry = `
$user = @{
  ULSP_SMOKE = @('String', '/smoke/ulsp'); ULSP_TOOLS = @('String', '/tools;${bin}')
  ULSP_MOVED = @('String', '/new'); ULSP_BELOW = @('ExpandString', '%ULSP_MOVED%/below')
  ULSP_ITSELF = @('ExpandString', '%ULSP_ITSELF%/a'); ULSP_BOTH = @('String', '/mine')
}
$machine = @{ ULSP_ALL = @('String', '/all'); ULSP_BOTH = @('String', '/all') }`;

  /** What it says of each PATH, given as its kind and its text, and of where ulsp was installed. */
  async function said(paths: ReadonlyArray<readonly [string, string, string?]>) {
    using scratch = scratchDir('ulsp-install-path-');
    const file = join(scratch.dir, 'path.ps1');
    // All in one: a PowerShell burns a second to start.
    const cases = paths.map(
      ([kind, value, to = bin]) => `$user.Path = @('${kind}', '${value}'); $bin = '${to}'
Write-Host 'CASE'
. {
${part}
}`,
    );
    await Bun.write(
      file,
      `$ErrorActionPreference = 'Stop'
class Key {
  [hashtable]$Has
  Key([hashtable]$has) { $this.Has = $has }
  [object] GetValue([string]$name, [object]$without, [string]$how) { return $this.Has[$name][1] }
  [string[]] GetValueNames() { return $this.Has.Keys }
  [string] GetValueKind([string]$name) { return $this.Has[$name][0] }
}
function Get-Item {
  param($LiteralPath)
  if ($LiteralPath -eq 'HKCU:\\Environment') { return [Key]::new($user) }
  if ($LiteralPath -like 'HKLM:\\*\\Environment') { return [Key]::new($machine) }
  throw "no $LiteralPath"
}
function Set-ItemProperty { param($LiteralPath, $Name, $Value, $Type) Write-Host "WROTE $Type $Value" }
$AddToPath = $true
${registry}
${cases.join('\n')}`,
    );
    const done = await run(['pwsh', '-NoProfile', '-NonInteractive', '-File', file], undefined, {
      ...process.env,
      OS: 'Windows_NT',
      // This terminal: opened before the user changed a name, and with one of its own.
      ULSP_MOVED: '/old',
      ULSP_HERE: '/here',
      USERPROFILE: '/users/maria',
      NO_COLOR: '1',
      POWERSHELL_TELEMETRY_OPTOUT: '1',
    });
    expect({ code: done.code, stderr: done.stderr }).toEqual({ code: 0, stderr: '' });
    return done.stdout.split('CASE\n').slice(1);
  }
  /** The PATH it writes, or nothing. */
  const writtenIn = (one = '') => /^WROTE (.*)$/m.exec(one)?.[1];

  it('finds the directory where Windows would, by the kind of PATH', async () => {
    const named = '%ULSP_SMOKE%/bin';
    const cases = [
      ['ExpandString', named, undefined],
      // Nothing expands it there, so whoever types `ulsp` finds none.
      ['String', named, `String ${named};${bin}`],
      ['String', `/a;${bin}`, undefined],
      // One name may hold several directories.
      ['ExpandString', '/a;%ULSP_TOOLS%', undefined],
      ['ExpandString', '%ULSP_SMOKE%/a;', `ExpandString %ULSP_SMOKE%/a;${bin}`],
      ['String', '', `String ${bin}`],
    ] as const;
    const after = (await said(cases.map(([kind, value]) => [kind, value]))).map(writtenIn);
    expect(cases.map(([kind, value], i) => [kind, value, after[i]])).toEqual(
      cases.map((one) => [...one]),
    );
  });

  it('takes a %NAME% for what a new terminal has, not for what this one was opened with', async () => {
    const cases = [
      ['%ULSP_MOVED%/bin', '/new/bin', undefined],
      ['%ULSP_MOVED%/bin', '/old/bin', '%ULSP_MOVED%/bin;/old/bin'],
      ['%ULSP_BELOW%/bin', '/new/below/bin', undefined],
      ['%ULSP_BELOW%/bin', '/old/below/bin', '%ULSP_BELOW%/bin;/old/below/bin'],
      // Of this terminal alone: no other one will have it.
      ['%ULSP_HERE%/bin', '/here/bin', '%ULSP_HERE%/bin;/here/bin'],
      ['%ULSP_ALL%/bin', '/all/bin', undefined],
      // The user's comes before the machine's.
      ['%ULSP_BOTH%/bin', '/mine/bin', undefined],
      // Windows makes it for each session, and it is in no registry.
      ['%USERPROFILE%/bin', '/users/maria/bin', undefined],
      ['%ulsp_moved%/a;100%;%ULSP_MOVED%/bin', '/new/bin', undefined],
      // It names itself, and that ends.
      ['%ULSP_ITSELF%;%PATH%;%ULSP_MOVED%/bin', '/new/bin', undefined],
    ] as const;
    const all = await said(cases.map(([path, to]) => ['ExpandString', path, to]));
    expect(cases.map(([path, to], i) => [path, to, writtenIn(all[i])])).toEqual(
      cases.map(([path, to, after]) => [path, to, after && `ExpandString ${after}`]),
    );
  });

  it('adds no directory that PATH would read as another one, and says what to do', async () => {
    const percent = '/tools/%ULSP_SMOKE%/bin';
    const [expanded, plain, two, unknown] = await said([
      ['ExpandString', '/a', percent],
      ['String', '/a', percent],
      ['String', '/a', '/tools;old/bin'],
      // Nothing has that name, so it stays as it is written.
      ['ExpandString', '/a', '/tools/%ULSP_NO_SUCH%/bin'],
    ]);
    expect(writtenIn(expanded)).toBeUndefined();
    expect(expanded).toContain(
      `${percent} is not on your PATH and was not added: Windows would look in /tools//smoke/ulsp/bin instead`,
    );
    expect(expanded).toContain('run this again with a -Prefix that has no % or ; in it');
    expect(expanded).not.toContain('added /');
    expect(writtenIn(plain)).toBe(`String /a;${percent}`);
    expect(writtenIn(two)).toBeUndefined();
    expect(two).toContain('Windows would look in /tools and in old/bin instead');
    expect(writtenIn(unknown)).toBe('ExpandString /a;/tools/%ULSP_NO_SUCH%/bin');
  });
});
