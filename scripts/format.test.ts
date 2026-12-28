import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, cpSync, mkdirSync, symlinkSync } from 'node:fs';
import { join } from 'node:path';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { PINNED_CLANG_FORMAT } from './lib/prereqs.ts';
import { scratchDir } from './lib/scratch.ts';

// A hang guard, not a speed check (scripts/deps.test.ts).
setDefaultTimeout(60_000);

const UGLY = { cpp: 'int   x;\n', ts: 'export const a = "b"\n', md: '* a\n' };
const FINE = { cpp: 'int x;\n', ts: "export const a = 'b';\n", md: '- a\n' };

/** A clang-format for these files: CI's script tests have none. */
const CLANG_FORMAT = `#!/bin/sh
case "$1" in
  --version) echo 'clang-format version 18.1.8' ;;
  -i) shift; sed -i.bak 's/   / /' "$@" ;;
  --dry-run)
    shift 2; bad=0
    for file; do ! grep -q '   ' "$file" || { echo "$file:1:4: error: code should be clang-formatted" >&2; bad=1; }; done
    exit $bad ;;
esac
`;

/** bin/fmt itself, in a repository of its own. */
describe('bin/fmt', () => {
  let scratch: ReturnType<typeof scratchDir>;
  let root: string;
  const git = async (...args: string[]) => {
    const done = await run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', ...args], root);
    expect({ args, code: done.code }).toEqual({ args, code: 0 });
  };
  const write = (path: string, text: string) => Bun.write(join(root, path), text);
  const text = (path: string) => Bun.file(join(root, path)).text();
  const fmt = (args: string[], cwd = root) =>
    run([join(root, 'bin/fmt'), ...args], cwd, {
      ...process.env,
      CLANG_FORMAT: undefined,
      PATH: `${root}/tmp/bin:${process.env.PATH}`,
    });

  beforeEach(async () => {
    scratch = scratchDir('ulsp-fmt-');
    root = scratch.dir;
    for (const path of ['bin', 'scripts', '.clang-format', 'package.json'])
      cpSync(`${REPO_ROOT}/${path}`, join(root, path), { recursive: true });
    await write('biome.json', '{ "javascript": { "formatter": { "quoteStyle": "single" } } }');
    symlinkSync(`${REPO_ROOT}/node_modules`, join(root, 'node_modules'));
    await write('.gitignore', 'node_modules\ntmp\n*.bak\n');
    await write(`tmp/bin/${PINNED_CLANG_FORMAT}`, CLANG_FORMAT);
    chmodSync(join(root, 'tmp/bin', PINNED_CLANG_FORMAT), 0o755);
    mkdirSync(join(root, 'engine/src'), { recursive: true });
    await write('engine/src/old.cpp', UGLY.cpp);
    await git('init', '-q');
    await git('add', '-A');
    await git('commit', '-qm', 'all');
    await git('update-ref', 'refs/remotes/origin/main', 'HEAD');
    await write('engine/src/a.cpp', UGLY.cpp);
    await write('tool.ts', UGLY.ts);
    await write('notes.md', UGLY.md);
    await write('plugins/x/plugin.lua', 'return   {}\n');
  });
  afterEach(() => scratch[Symbol.dispose]());

  it('formats each file it is given with what formats its kind, from wherever it is typed', async () => {
    const given = ['../src/a.cpp', join(root, 'tool.ts'), '../../plugins/x/plugin.lua', 'gone.cpp'];
    mkdirSync(join(root, 'engine/include'));
    const done = await fmt(given, join(root, 'engine/include'));
    expect(done.code).toBe(0);
    expect(await text('engine/src/a.cpp')).toBe(FINE.cpp);
    expect(await text('tool.ts')).toBe(FINE.ts);
    expect(await text('notes.md')).toBe(UGLY.md);
    expect(done.stdout).toContain('nothing formats plugins/x/plugin.lua');
  });

  it('alone formats what differs from main, and nothing else', async () => {
    expect((await fmt([])).code).toBe(0);
    expect(await text('engine/src/a.cpp')).toBe(FINE.cpp);
    expect(await text('tool.ts')).toBe(FINE.ts);
    expect(await text('notes.md')).toBe(FINE.md);
    expect(await text('engine/src/old.cpp')).toBe(UGLY.cpp);
    await fmt(['--all']);
    expect(await text('engine/src/old.cpp')).toBe(FINE.cpp);
  });

  it('--check changes nothing, and says in a line which files and what to type', async () => {
    const whole = await fmt(['--check']);
    expect(whole.code).toBe(1);
    expect(whole.stderr).toBe(
      '✖  2 file(s) are not formatted. Fix: bin/fmt engine/src/a.cpp engine/src/old.cpp\n',
    );
    expect(await text('engine/src/a.cpp')).toBe(UGLY.cpp);
    expect((await fmt(['--check', 'tool.ts'])).code).toBe(1);
    expect(await text('tool.ts')).toBe(UGLY.ts);
  });
});
