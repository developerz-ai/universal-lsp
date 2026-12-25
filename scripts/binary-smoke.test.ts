import { describe, expect, it } from 'bun:test';
import { chmodSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { scratchDir } from './lib/scratch.ts';

const GOLDENS = join(REPO_ROOT, 'tests/engine/cli/golden');

/** A `ulsp` in sh that answers as a good release does, but for the verbs `changed` has. */
async function smoke(changed: Record<string, string> = {}, flags: string[] = []) {
  using scratch = scratchDir('ulsp-binary-smoke-test-');
  const reply = (id: number, result: object) =>
    `echo '${JSON.stringify({ jsonrpc: '2.0', id, result })}'`;
  const verbs: Record<string, string> = {
    '--version': 'echo 1.2.3',
    init: ':',
    search: `cat '${GOLDENS}/search.txt'`,
    relations: `cat '${GOLDENS}/relations.txt'`,
    impact: `cat '${GOLDENS}/impact.txt'`,
    serve: [
      'cat > /dev/null',
      reply(1, { serverInfo: { name: 'ulsp', version: '1.2.3' } }),
      reply(2, { content: [{ type: 'text', text: 'status: ok' }] }),
    ].join('; '),
    ...changed,
  };
  const cases = Object.entries(verbs).map(([verb, body]) => `  ${verb}) ${body} ;;`);
  const binary = join(scratch.dir, 'ulsp');
  writeFileSync(binary, `#!/bin/sh\ncase "$1" in\n${cases.join('\n')}\nesac\n`);
  chmodSync(binary, 0o755);
  const done = await run(['bun', 'run', 'scripts/binary-smoke.ts', ...flags, binary], REPO_ROOT);
  return { code: done.code, out: done.stdout + done.stderr };
}

describe('the smoke of a built binary', () => {
  it('passes one that answers as the suite holds it to', async () => {
    const { code, out } = await smoke();
    expect(out).toContain('ulsp 1.2.3 indexes, answers and serves MCP');
    expect(code).toBe(0);
  });

  it.each([
    ['init', 'exit 139', 'exited 139'],
    ['impact', 'echo nothing', 'does not answer as the suite'],
    ['serve', 'cat > /dev/null', 'MCP initialize did not answer'],
  ])('fails one whose `%s` is broken, and says how', async (verb, body, reason) => {
    const { code, out } = await smoke({ [verb]: body });
    expect(out).toContain(reason);
    expect(code).toBe(1);
  });

  it.each([
    [{ automatic: false, held_by: 'environment' }, 0],
    [{ automatic: true }, 0],
    [{ automatic: false, held_by: 'development_build' }, 1],
    [undefined, 1],
  ])('takes %j for a release: exit %i', async (updates, exit) => {
    const daemon = `echo '${JSON.stringify({ data: { updates } })}'; exit 1`;
    const { code, out } = await smoke({ daemon }, ['--release']);
    expect(out.includes('takes itself for a development build')).toBe(exit === 1);
    expect(code).toBe(exit);
  });
});
