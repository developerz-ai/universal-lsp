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
