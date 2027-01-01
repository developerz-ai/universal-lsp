import { describe, expect, it } from 'bun:test';
import { chmodSync, cpSync, mkdirSync, readdirSync, realpathSync, symlinkSync } from 'node:fs';
import { tmpdir } from 'node:os';

import { run, shellWord } from './cmd.ts';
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
  for (const script of ['check', 'dev', 'format', 'pr', 'setup', 'qa/main', 'release/main'])
    await Bun.write(`${root}/scripts/${script}.ts`, "console.log('the script ran');");
  await Bun.write(
    `${root}/a.test.ts`,
    "import { it } from 'bun:test'; it('runs', () => console.log('the script ran'));",
  );
  for (const shim of readdirSync(`${root}/bin`)) chmodSync(`${root}/bin/${shim}`, 0o755);
  return root;
}

/** A child PATH with just Bun and the shell utilities the shims need. */
function shimEnv(root: string, bun = process.execPath) {
  const path = `${root}/tools`;
  mkdirSync(path);
  for (const tool of ['bash', 'dirname', 'sh']) {
    const executable = Bun.which(tool);
    if (executable === null) throw new Error(`Test requires ${tool}`);
    symlinkSync(executable, `${path}/${tool}`);
  }
  symlinkSync(bun, `${path}/bun`);
  return { PATH: path };
}

async function executable(path: string, body: string) {
  await Bun.write(path, `#!/usr/bin/env bash\n${body}\n`);
  chmodSync(path, 0o755);
}

/** Every command of bin/ that runs a script, from a directory of somebody else. */
const SHIMS = readdirSync(`${REPO_ROOT}/bin`);

describe('the Bun a script needs', () => {
  it('is asked for before the script runs, by every command of bin/ and by bun itself', async () => {
    const root = await repository('99.0.0');
    const env = shimEnv(root);
    const ran = [
      ...SHIMS.map((shim) => [[`${root}/bin/${shim}`], tmpdir()] as const),
      [['bun', 'run', 'scripts/dev.ts'], root] as const,
      [['bun', 'test', './a.test.ts'], root] as const,
    ];
    for (const [argv, cwd] of ran) {
      const { code, stdout, stderr } = await run([...argv], cwd, env);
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
      const env = shimEnv(root);
      for (const shim of SHIMS)
        expect(await run([`${root}/bin/${shim}`], tmpdir(), env)).toEqual({
          code: 0,
          stdout: 'the script ran\n',
          stderr: '',
        });
    }
  });
});

it.if(process.platform === 'linux')('setup checks LLVM under the installed Bun', async () => {
  const pin = (await Bun.file(`${REPO_ROOT}/.bun-version`).text()).trim();
  const root = await repository(pin);
  const oldBun = `${root}/old-bun`;
  await executable(oldBun, 'echo "default Bun 1.4.4 launched" >&2; exit 1');
  const env = shimEnv(root, oldBun);
  for (const path of [
    'scripts/setup.ts',
    ...['affected', 'cli', 'cmd', 'git', 'log', 'prereqs', 'tree-lock'].map(
      (name) => `scripts/lib/${name}.ts`,
    ),
  ]) {
    cpSync(`${REPO_ROOT}/${path}`, `${root}/${path}`);
  }

  const installed = `${root}/mise install`;
  mkdirSync(`${installed}/bin`, { recursive: true });
  // The compatible Bun is installed but not on the default PATH.
  symlinkSync(process.execPath, `${installed}/bin/bun`);
  const tools = env.PATH;
  await executable(
    `${tools}/mise`,
    `[[ "$#" == 2 && "$1" == where && "$2" == ${shellWord(`bun@${pin}`)} ]] || exit 2\n` +
      `printf '%s\\n' ${shellWord(installed)}`,
  );
  for (const tool of ['ninja', 'g++', 'git', 'valgrind', 'clang', 'clang++']) {
    await executable(`${tools}/${tool}`, 'echo "fixture version"');
  }
  await executable(`${tools}/clang-format-18`, 'echo "clang-format version 18.0.0"');
  await executable(
    `${tools}/cmake`,
    '[[ "$1" == --version ]] && exit 0\necho "CMake configure launched" >&2; exit 2',
  );

  const { code, stdout, stderr } = await run([`${root}/bin/setup`], tmpdir(), env);
  expect(code).toBe(1);
  expect(stderr).not.toContain('default Bun 1.4.4 launched');
  expect(stdout).toContain('✔  tools: cmake, ninja,');
  expect(stderr).toContain(
    'llvm-symbolizer-18 MISSING — the Linux crash symbolization tests. Install: sudo apt install llvm-18',
  );
  expect(stdout).not.toContain('script dependencies installed');
  expect(stdout).not.toContain('Configuring the dev build tree');
  expect(stderr).not.toContain('CMake configure launched');
});
