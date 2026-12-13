import { expect, it, setDefaultTimeout } from 'bun:test';
import { existsSync, mkdirSync, readFileSync, rmSync } from 'node:fs';
import { dirname } from 'node:path';

import { run, shellWord } from './cmd.ts';

// A hang guard, not a speed check (scripts/deps.test.ts).
setDefaultTimeout(60_000);

it('passes updated environment values to child processes', async () => {
  const key = 'ULSP_SUBPROCESS_ENV_TEST';
  const old = process.env[key];
  process.env[key] = 'from-parent';
  try {
    const argv = [process.execPath, '-e', `console.log(process.env.${key})`];
    expect((await run(argv)).stdout.trim()).toBe('from-parent');
    expect((await run(argv, undefined, { [key]: 'explicit' })).stdout.trim()).toBe('explicit');
  } finally {
    if (old === undefined) delete process.env[key];
    else process.env[key] = old;
  }
});

it('passes environment changes through runOrThrow', async () => {
  const modulePath = new URL('./cmd.ts', import.meta.url).href;
  const check = 'process.exit(process.env.ULSP_RUN_OR_THROW_ENV === "set" ? 0 : 91)';
  const wrapper = `
    import { runOrThrow } from ${JSON.stringify(modulePath)};
    process.env.ULSP_RUN_OR_THROW_ENV = "set";
    await runOrThrow([process.execPath, "-e", ${JSON.stringify(check)}]);
  `;
  expect((await run([process.execPath, '-e', wrapper])).code).toBe(0);
});

/** A wrapper that attaches `tree`, which prints a grandchild's pid; what is left after SIGTERM. */
async function terminated(tree: string) {
  const modulePath = new URL('./cmd.ts', import.meta.url).href;
  const proc = Bun.spawn(
    [
      process.execPath,
      '-e',
      `import { attach } from ${JSON.stringify(modulePath)};
       await attach(['sh', '-c', ${JSON.stringify(tree)}]);`,
    ],
    // As a person starts it, though bin/check may have started this test.
    { stdout: 'pipe', env: { ...process.env, ULSP_SCRIPT_GROUP: undefined } },
  );
  const { value } = await proc.stdout.getReader().read();
  const grandchild = Number(new TextDecoder().decode(value));
  const alive = () => {
    const state = Bun.spawnSync(['ps', '-o', 'stat=', '-p', String(grandchild)]).stdout.toString();
    return /^[^Z]/.test(state);
  };
  expect(alive()).toBe(true);
  proc.kill('SIGTERM');
  expect(await proc.exited).toBe(143);
  for (let i = 0; i < 50 && alive(); i++) await Bun.sleep(20);
  const left = alive();
  if (left) process.kill(grandchild, 'SIGKILL');
  return left;
}

// As `cmake --build` does: a parent that dies of SIGTERM without telling its child.
it('takes everything it started down with it on SIGTERM, grandchildren included', async () => {
  expect(await terminated('sleep 300 & echo $!; wait')).toBe(false);
});

it('kills a grandchild that ignores SIGTERM, though its parent is gone at once', async () => {
  // It says its pid itself, once the signal is ignored.
  const stubborn = `sh -c 'trap "" TERM; echo $$; while :; do sleep 0.1; done'`;
  expect(await terminated(`${stubborn} & wait`)).toBe(false);
});

it('ends a worker whose launcher is gone but that still holds the output open', async () => {
  // `run` waits for the output, so it prints nothing: the worker says its pid in a file.
  const file = `${import.meta.dir}/../../tmp/cmd-test-${process.pid}`;
  mkdirSync(dirname(file), { recursive: true });
  const modulePath = new URL('./cmd.ts', import.meta.url).href;
  const script = `import { run } from ${JSON.stringify(modulePath)};
    await run(['sh', '-c', 'sleep 300 & echo $! > "$1"', 'sh', ${JSON.stringify(file)}]);`;
  const proc = Bun.spawn([process.execPath, '-e', script], {
    env: { ...process.env, ULSP_SCRIPT_GROUP: undefined },
  });
  while (!existsSync(file) || readFileSync(file, 'utf8') === '') await Bun.sleep(20);
  await Bun.sleep(200); // The launcher has exited.
  const worker = readFileSync(file, 'utf8').trim();
  rmSync(file);
  proc.kill('SIGTERM');
  expect(await proc.exited).toBe(143);
  const left = Bun.spawnSync(['ps', '-o', 'stat=', '-p', worker]).stdout.toString();
  expect(left).not.toMatch(/^[^Z]/);
});

it('quotes a word for the shell only when it needs it', async () => {
  for (const word of ['a b', "it's", '$(x)', 'a;b', '*', '']) {
    expect((await run(['sh', '-c', `printf %s ${shellWord(word)}`])).stdout).toBe(word);
  }
  expect(shellWord('-DA=b/c.ts')).toBe('-DA=b/c.ts');
});
