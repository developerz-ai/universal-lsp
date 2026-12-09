import { expect, it } from 'bun:test';
import { run } from './cmd.ts';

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
