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

  /** What it writes over each PATH, given as its kind and its text: another one, or nothing. */
  async function written(paths: ReadonlyArray<readonly [string, string]>) {
    using scratch = scratchDir('ulsp-install-path-');
    const file = join(scratch.dir, 'path.ps1');
    // All in one: a PowerShell burns a second to start.
    const cases = paths.map(
      ([kind, value]) => `$kindThere = '${kind}'; $valueThere = '${value}'
Write-Host 'CASE'
. {
${part}
}`,
    );
    await Bun.write(
      file,
      `$ErrorActionPreference = 'Stop'
class Key {
  [object] GetValue([string]$name, [string]$without, [string]$how) { return $script:valueThere }
  [string[]] GetValueNames() { return @('Path') }
  [string] GetValueKind([string]$name) { return $script:kindThere }
}
function Get-Item { [Key]::new() }
function Set-ItemProperty { param($LiteralPath, $Name, $Value, $Type) Write-Host "WROTE $Type $Value" }
$AddToPath = $true
$bin = '${bin}'
${cases.join('\n')}`,
    );
    const done = await run(['pwsh', '-NoProfile', '-NonInteractive', '-File', file], undefined, {
      ...process.env,
      OS: 'Windows_NT',
      ULSP_SMOKE: '/smoke/ulsp',
      NO_COLOR: '1',
      POWERSHELL_TELEMETRY_OPTOUT: '1',
    });
    expect({ code: done.code, stderr: done.stderr }).toEqual({ code: 0, stderr: '' });
    const said = done.stdout.split('CASE\n').slice(1);
    return said.map((one) => /^WROTE (.*)$/m.exec(one)?.[1]);
  }

  it('finds the directory where Windows would, by the kind of PATH', async () => {
    const named = '%ULSP_SMOKE%/bin';
    const cases = [
      ['ExpandString', named, undefined],
      // Nothing expands it there, so whoever types `ulsp` finds none.
      ['String', named, `String ${named};${bin}`],
      ['String', `/a;${bin}`, undefined],
      ['ExpandString', '%ULSP_SMOKE%/a;', `ExpandString %ULSP_SMOKE%/a;${bin}`],
      ['String', '', `String ${bin}`],
    ] as const;
    const after = await written(cases.map(([kind, value]) => [kind, value]));
    expect(cases.map(([kind, value], i) => [kind, value, after[i]])).toEqual(
      cases.map((one) => [...one]),
    );
  });
});
