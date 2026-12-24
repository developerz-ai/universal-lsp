/** Runs a command and says what it cost, or stops it with all it started. */
import { readFileSync } from 'node:fs';
import { open } from 'node:fs/promises';
import { join } from 'node:path';

import { track } from './cmd.ts';
import { scratchDir } from './scratch.ts';

export interface Measured {
  wall: number;
  /** User + system, every thread and reaped child. Undefined on Windows, which cannot tell. */
  cpu?: number;
  code: number;
  /** How it ended, when not with exit code 0. */
  died?: string;
  /** Both streams, as a terminal would show them. */
  output: string;
  stopped: boolean;
}

/** `proc` and every process of its group, at once. */
function kill(proc: Bun.Subprocess): void {
  if (process.platform === 'win32') {
    const tree = ['taskkill', '/PID', String(proc.pid), '/T', '/F'];
    if (Bun.spawnSync(tree, { stdout: 'ignore', stderr: 'ignore' }).exitCode !== 0)
      proc.kill('SIGKILL');
    return;
  }
  try {
    process.kill(-proc.pid, 'SIGKILL');
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code !== 'ESRCH') proc.kill('SIGKILL');
  }
}

/** Runs `argv` in `cwd` until it ends or `overdue`, asked every `every` seconds, says to stop it. */
export async function measured(
  argv: string[],
  cwd: string,
  env: Record<string, string | undefined>,
  overdue: (seconds: number) => boolean,
  every: number,
): Promise<Measured> {
  using scratch = scratchDir('ulsp-test-measure-');
  const path = join(scratch.dir, 'output');
  // A descendant can inherit the output's descriptor and outlive the command. In a file it holds
  // nothing up: only the command itself is waited for.
  const output = await open(path, 'a');
  try {
    const started = performance.now();
    const seconds = () => (performance.now() - started) / 1000;
    const proc = Bun.spawn(argv, {
      cwd,
      env,
      detached: process.platform !== 'win32',
      stdin: 'ignore',
      stdout: output.fd,
      stderr: output.fd,
    });
    let stopped = false;
    const watch = setInterval(() => {
      if (stopped || !overdue(seconds())) return;
      stopped = true;
      kill(proc);
    }, every * 1000);
    const code = await track(proc, proc.exited).finally(() => clearInterval(watch));
    const wall = seconds();
    const usage = process.platform === 'win32' ? undefined : proc.resourceUsage();
    return {
      wall,
      ...(usage === undefined ? {} : { cpu: Number(usage.cpuTime.total) / 1e6 }),
      code,
      ...(code === 0 ? {} : { died: String(proc.signalCode ?? `exit ${code}`) }),
      output: readFileSync(path, 'utf8').replaceAll('\r\n', '\n'),
      stopped,
    };
  } finally {
    await output.close();
  }
}
