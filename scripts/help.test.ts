import { describe, expect, it } from 'bun:test';
import {
  chmodSync,
  existsSync,
  mkdtempSync,
  readdirSync,
  readFileSync,
  rmSync,
  writeFileSync,
} from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { commandName, COMMANDS as DEV } from './dev.ts';
import { CATALOG } from './help.ts';
import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { runPool } from './lib/pool.ts';
import { readReality } from './lint/agent-docs.ts';
import { COMMANDS as PR } from './pr.ts';

/**
 * A command nobody can discover is a command nobody runs. The catalog is the one
 * list, so a new bin/ script or bin/dev subcommand must land in it.
 */
const RAW = new Set(['bin/dev run', 'bin/dev bench', 'bin/dev profile', 'bin/dev tidy']);
const listed = CATALOG.map(([cmd]) => cmd);

describe('help catalog', () => {
  it('lists every script under bin/', () => {
    const missing = readdirSync(`${REPO_ROOT}/bin`)
      .map((name) => `bin/${name}`)
      .filter((bin) => !listed.some((cmd) => cmd === bin || cmd.startsWith(`${bin} `)));
    expect(missing).toEqual([]);
  });

  it('lists every bin/dev subcommand, and agent-docs reads the same list', async () => {
    const names = DEV.map(commandName);
    expect(names.length).toBeGreaterThan(10);
    expect(listed).toEqual(expect.arrayContaining(DEV.map(({ usage }) => usage)));
    expect([...(await readReality(REPO_ROOT)).devSubs].sort()).toEqual(names.sort());
  });

  it('lists every bin/pr subcommand', () => {
    expect(PR.length).toBe(5);
    expect(listed).toEqual(expect.arrayContaining(PR.map(({ usage }) => usage)));
  });

  it('lists each command once', () => {
    expect(new Set(listed).size).toBe(listed.length);
  });
});

describe('every command', () => {
  const commands = [
    ...new Set(
      listed
        .filter((cmd) => !cmd.startsWith('bun test ') /* Bun's own */)
        .map((cmd) => cmd.replace(/ [-[<].*/, '').split(' ')),
    ),
  ];
  // Any program one of them would act through answers by failing the test.
  const guarded = async (argv: string[]) => {
    const stubs = mkdtempSync(join(tmpdir(), 'ulsp-help-'));
    try {
      const acted = join(stubs, 'acted');
      for (const tool of [
        'cmake',
        'ctest',
        'clang-format',
        'clang-format-18',
        'apt-get',
        'sudo',
        'gh',
        'git',
        'rm',
      ]) {
        writeFileSync(join(stubs, tool), `#!/bin/sh\necho "${tool} $*" >> "${acted}"\nexit 9\n`);
        chmodSync(join(stubs, tool), 0o755);
      }
      const result = await run(argv, REPO_ROOT, {
        ...process.env,
        GITHUB_OUTPUT: undefined,
        PATH: `${stubs}:${process.env.PATH}`,
      });
      return { ...result, acted: existsSync(acted) ? readFileSync(acted, 'utf8') : '' };
    } finally {
      rmSync(stubs, { recursive: true, force: true });
    }
  };

  it('answers --help, and refuses a flag it does not know, without acting', async () => {
    expect(commands.length).toBeGreaterThan(25);
    const probe = async (argv: string[]) => {
      const help = await guarded([...argv, '--help']);
      const answered = help.code === 0 && help.stdout.includes('usage: ') && help.acted === '';
      // A raw command hands its flags to the program it starts: no flag is unknown to it.
      if (RAW.has(argv.join(' '))) return answered ? [] : [{ argv, flag: '--help', ...help }];
      const odd = await guarded([...argv, '--no-such-flag']);
      const refused = odd.code === 2 && odd.stderr.includes('--no-such-flag') && odd.acted === '';
      return [
        ...(answered ? [] : [{ argv, flag: '--help', ...help }]),
        ...(refused ? [] : [{ argv, flag: '--no-such-flag', ...odd }]),
      ];
    };
    const failures = (await runPool(commands, 8, probe)).flat();
    expect(failures).toEqual([]);
  }, 120_000);
});
