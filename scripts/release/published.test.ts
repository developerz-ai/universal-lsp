import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from '../lib/git.ts';
import { SmokeError } from './install-smoke.ts';
import { eventually } from './published.ts';

describe('published.ts', () => {
  const quick = { tries: 3, pauseMs: 0 };

  it('waits for a place that is late, and says what it answered last when it stays so', async () => {
    let tries = 0;
    await eventually(async () => {
      if (++tries < 3) throw new SmokeError(`try ${tries}`);
    }, quick);
    expect(tries).toBe(3);
    const never = eventually(async () => {
      throw new SmokeError(`try ${++tries}`);
    }, quick);
    await expect(never).rejects.toThrow('try 6');
  });

  it('does not wait for a mistake of its own', async () => {
    let tries = 0;
    const broken = eventually(async () => {
      tries++;
      throw new TypeError('no such function');
    }, quick);
    await expect(broken).rejects.toThrow('no such function');
    expect(tries).toBe(1);
  });

  it('gets ulsp by the names that the README gives', async () => {
    const readme = await Bun.file(`${REPO_ROOT}/README.md`).text();
    const source = await Bun.file(`${REPO_ROOT}/scripts/release/published.ts`).text();
    const named = [...source.matchAll(/^const (?:RELEASES|PACKAGE) = '([^']+)'/gm)];
    expect(named.length).toBe(2);
    for (const [, name] of named) expect(readme).toContain(name as string);
    for (const script of ['install.sh', 'install.ps1'])
      expect(readme).toContain(`/releases/latest/download/${script}`);
  });
});
