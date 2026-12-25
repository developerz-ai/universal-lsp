import { describe, expect, it } from 'bun:test';
import { chmodSync, cpSync, readdirSync, realpathSync } from 'node:fs';
import { tmpdir } from 'node:os';

import { run } from './cmd.ts';
import { REPO_ROOT } from './git.ts';
import { scratchDir } from './scratch.ts';

/** bin/ and what runs before a script, in a repository that pins `needed`. */
async function repository(needed: string) {
  const root = realpathSync(scratchDir('ulsp-bun-version-').dir);
  for (const path of ['bin', 'bunfig.toml', 'scripts/lib/bun-version.ts'])
    cpSync(`${REPO_ROOT}/${path}`, `${root}/${path}`, { recursive: true });
  await Bun.write(`${root}/.bun-version`, `${needed}\n`);
  // Not the scripts themselves: what an older Bun makes of them is what nobody should see.
  await Bun.write(`${root}/scripts/lib/scratch-preload.ts`, '');
  for (const script of ['check', 'dev', 'format', 'pr', 'setup', 'qa/main'])
    await Bun.write(`${root}/scripts/${script}.ts`, "console.log('the script ran');");
  await Bun.write(
    `${root}/a.test.ts`,
    "import { it } from 'bun:test'; it('runs', () => console.log('the script ran'));",
  );
  for (const shim of readdirSync(`${root}/bin`)) chmodSync(`${root}/bin/${shim}`, 0o755);
  return root;
}

/** Every command of bin/ that runs a script, from a directory of somebody else. */
const SHIMS = readdirSync(`${REPO_ROOT}/bin`).filter((shim) => shim !== 'stop');

describe('the Bun a script needs', () => {
  it('is asked for before the script runs, by every command of bin/ and by bun itself', async () => {
    const root = await repository('99.0.0');
    const ran = [
      ...SHIMS.map((shim) => [[`${root}/bin/${shim}`], tmpdir()] as const),
      [['bun', 'run', 'scripts/dev.ts'], root] as const,
      [['bun', 'test', './a.test.ts'], root] as const,
    ];
    for (const [argv, cwd] of ran) {
      const { code, stdout, stderr } = await run([...argv], cwd);
      const said = stdout + stderr;
      expect({ argv, code, ran: said.includes('the script ran') }).toEqual({
        argv: [...argv],
        code: 1,
        ran: false,
      });
      expect(said).toContain(`needs Bun 99.0.0 or newer, and this is Bun ${Bun.version}`);
      expect(said).toContain('Run: bun upgrade');
    }
  });

  it('is this one, or an older one than this: then nothing is said', async () => {
    for (const needed of [Bun.version, '1.0.0']) {
      const root = await repository(needed);
      for (const shim of SHIMS)
        expect(await run([`${root}/bin/${shim}`], tmpdir())).toEqual({
          code: 0,
          stdout: 'the script ran\n',
          stderr: '',
        });
    }
  });
});
