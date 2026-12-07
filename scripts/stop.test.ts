import { describe, expect, it } from 'bun:test';
import { existsSync, mkdirSync, mkdtempSync, rmSync, symlinkSync } from 'node:fs';
import { createServer, type Server } from 'node:net';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { REPO_ROOT } from './lib/git.ts';

/** A live Unix socket at `path`. */
const listen = (path: string) =>
  new Promise<Server>((resolve, reject) => {
    const server = createServer();
    server.once('error', reject);
    server.listen(path, () => resolve(server));
  });

const stop = async (runtime: string) => {
  const proc = Bun.spawn([`${REPO_ROOT}/bin/stop`], {
    env: { PATH: process.env.PATH, XDG_RUNTIME_DIR: runtime },
    stdout: 'pipe',
    stderr: 'pipe',
  });
  const [stdout, stderr] = await Promise.all([
    new Response(proc.stdout).text(),
    new Response(proc.stderr).text(),
  ]);
  return { code: await proc.exited, stdout, stderr };
};

describe('bin/stop', () => {
  it('removes sockets and leaves a regular file that merely ends in .sock', async () => {
    const runtime = mkdtempSync(join(tmpdir(), 'ulsp-stop-'));
    mkdirSync(`${runtime}/ulsp`);
    const server = await listen(`${runtime}/ulsp/daemon.sock`);
    try {
      await Bun.write(`${runtime}/ulsp/trace.sock`, 'a capture, not a socket\n');

      const res = await stop(runtime);
      expect(res.code).toBe(0);
      expect(res.stdout).toContain('removed 1 socket(s)');
      expect(existsSync(`${runtime}/ulsp/daemon.sock`)).toBe(false);
      expect(existsSync(`${runtime}/ulsp/trace.sock`)).toBe(true);
    } finally {
      server.close();
      rmSync(runtime, { recursive: true, force: true });
    }
  });

  it("refuses a symlinked ulsp dir — the sockets behind it are another service's", async () => {
    const runtime = mkdtempSync(join(tmpdir(), 'ulsp-stop-'));
    mkdirSync(`${runtime}/other`);
    symlinkSync(`${runtime}/other`, `${runtime}/ulsp`);
    const server = await listen(`${runtime}/other/service.sock`);
    try {
      const res = await stop(runtime);
      expect(res.code).toBe(1);
      expect(res.stderr).toContain('is a symlink');
      expect(existsSync(`${runtime}/other/service.sock`)).toBe(true);
    } finally {
      server.close();
      rmSync(runtime, { recursive: true, force: true });
    }
  });

  it('says so when there is nothing to remove', async () => {
    const runtime = mkdtempSync(join(tmpdir(), 'ulsp-stop-'));
    try {
      const res = await stop(runtime);
      expect(res.code).toBe(0);
      expect(res.stdout).toContain('no sockets under');
    } finally {
      rmSync(runtime, { recursive: true, force: true });
    }
  });
});
