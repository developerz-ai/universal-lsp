import { describe, expect, it } from 'bun:test';
import { chmodSync, existsSync, mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';

interface Step {
  id?: string;
  name?: string;
  uses?: string;
  if?: string;
  run?: string;
  env?: Record<string, string>;
  with?: Record<string, string>;
}

/**
 * The script itself against a `sudo` that records what it was asked to do and an
 * apt index that knows `known`: the command strings being there proves no control flow.
 */
async function install(opts: { cached?: string; dpkg?: number; lacks?: string; known: string[] }) {
  const temp = mkdtempSync(join(tmpdir(), 'ulsp-apt-'));
  const log = join(temp, 'sudo.log');
  try {
    const stub = async (name: string, body: string) => {
      await Bun.write(join(temp, 'bin', name), `#!/bin/sh\n${body}\n`);
      chmodSync(join(temp, 'bin', name), 0o755);
    };
    await stub(
      'sudo',
      `echo "$1 $2" >> "${log}"\n[ "$1" = dpkg ] && exit ${opts.dpkg ?? 0}\nexit 0`,
    );
    await stub('dpkg', `case " $* " in *" ${opts.lacks ?? '-'} "*) exit 1 ;; esac; exit 0`);
    await stub(
      'apt-cache',
      `case " ${opts.known.join(' ')} " in *" $2 "*) exit 0 ;; esac; exit 100`,
    );
    const script = `${REPO_ROOT}/scripts/ci/apt-install.sh`;
    const result = await run([script, join(temp, 'debs'), 'ninja-build', 'valgrind'], temp, {
      PATH: `${temp}/bin:${process.env.PATH}`,
      CACHED: opts.cached ?? '',
      ImageVersion: '20261207.23.1',
    });
    const calls = existsSync(log) ? readFileSync(log, 'utf8').trim().split('\n') : [];
    return { code: result.code, out: result.stdout + result.stderr, calls };
  } finally {
    rmSync(temp, { recursive: true, force: true });
  }
}

const known = ['ninja-build', 'valgrind'];
const apt = ['apt-get update', 'apt-get install', 'rm -rf', 'chown -R'];

describe('scripts/ci/apt-install.sh', () => {
  it('installs cached .debs without touching the network', async () => {
    // Even on a runner whose apt index is empty: that is the point of the cache.
    expect(await install({ cached: 'true', known: [] })).toMatchObject({
      code: 0,
      calls: ['dpkg --install'],
    });
  });

  it('falls back to apt on a miss, and when the cached archive no longer installs', async () => {
    expect(await install({ known })).toMatchObject({ code: 0, calls: apt });
    expect(await install({ cached: 'true', dpkg: 1, known })).toMatchObject({
      code: 0,
      calls: ['dpkg --install', ...apt],
    });
  });

  it('falls back to apt when the cached archive predates a package of the list', async () => {
    expect(await install({ cached: 'true', lacks: 'valgrind', known })).toMatchObject({
      code: 0,
      calls: ['dpkg --install', ...apt],
    });
  });

  it('names the runner fault when update succeeds without the Ubuntu index (#192)', async () => {
    const result = await install({ known: ['ninja-build'] });
    expect(result.code).toBe(100);
    expect(result.calls).toEqual(['apt-get update']);
    expect(result.out).toContain('::error::apt-get update succeeded but the index has no valgrind');
    expect(result.out).toContain('20261207.23.1');
  });
});

describe('the workflows that cache .debs', () => {
  it('key them on the runner image, keep them out of the checkout, and save each once', async () => {
    const users: string[] = [];
    const saves: string[] = [];
    for (const file of ['ci.yml', 'micro.yml']) {
      const yaml = await Bun.file(`${REPO_ROOT}/.github/workflows/${file}`).text();
      const jobs = (Bun.YAML.parse(yaml) as { jobs: Record<string, { steps: Step[] }> }).jobs;
      for (const [id, { steps }] of Object.entries(jobs)) {
        const at = steps.findIndex((s) => s.run?.startsWith('scripts/ci/apt-install.sh'));
        if (at < 0) {
          // Windows and macOS aside, no job reaches for apt on its own.
          expect(steps.filter((s) => s.run?.includes('apt-get'))).toEqual([]);
          continue;
        }
        const name = /^scripts\/ci\/apt-install\.sh "\$\{RUNNER_TEMP\}\/(apt-[a-z]+)" /.exec(
          steps[at]?.run ?? '',
        )?.[1] as string;
        const path = `$${'{{ runner.temp }}'}/${name}`;
        const restore = steps[at - 1];
        expect(restore?.id).toBe('apt');
        expect(restore?.with).toEqual({
          path,
          key: `${name}-$${'{{ steps.image.outputs.version }}'}`,
        });
        expect(steps[at - 2]?.run).toContain('${ImageVersion:-unknown}');
        expect(steps[at]?.env).toEqual({ CACHED: `$${'{{ steps.apt.outputs.cache-hit }}'}` });
        users.push(name);
        for (const save of steps.filter((s) => s.with?.path === path && s !== restore)) {
          expect(save.uses).toStartWith('actions/cache/save@');
          expect(save.if).toStartWith(
            "github.event_name == 'push' && github.ref == 'refs/heads/main' && steps.apt.outputs.cache-hit != 'true'",
          );
          // A matrix job saves from one cell: the others would race it for the key.
          if (id === 'build') expect(save.if).toEndWith("&& matrix.compiler == 'gcc'");
          if (id === 'tidy') expect(save.if).toEndWith('&& strategy.job-index == 0');
          // The same entry as the release job's, on the pushes that skip that job.
          if (id === 'fill') expect(save.if).toEndWith("&& matrix.cache == 'release'");
          else saves.push(name);
        }
      }
    }
    expect(saves.sort()).toEqual([...new Set(users)].sort());
    expect(users.length).toBeGreaterThan(saves.length);
  });
});
