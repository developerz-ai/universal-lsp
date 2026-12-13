import { expect, it, setDefaultTimeout } from 'bun:test';
import { run } from './cmd.ts';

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

it('takes everything it started down with it on SIGTERM, grandchildren included', async () => {
  const modulePath = new URL('./cmd.ts', import.meta.url).href;
  // As `cmake --build` does: a parent that dies of SIGTERM without telling its child.
  const tree = 'sleep 300 & echo $!; wait';
  const proc = Bun.spawn(
    [
      process.execPath,
      '-e',
      `import { attach } from ${JSON.stringify(modulePath)};
       await attach(['sh', '-c', ${JSON.stringify(tree)}]);`,
    ],
    { stdout: 'pipe' },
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
  expect(alive()).toBe(false);
});
