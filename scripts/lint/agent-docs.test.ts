import { describe, expect, it } from 'bun:test';
import { symlinkSync } from 'node:fs';

import { fixture } from '../lib/fixture.ts';
import { ROOT_CHARS, run } from './agent-docs.ts';

const DEV = [
  'export const COMMANDS: Command[] = [',
  ...['build [preset]', 'asan', 'tsan [regex]'].map((u) => `  {\n    usage: 'bin/dev ${u}',\n  },`),
  "      usage: 'bin/dev nested',",
  '];',
  '',
].join('\n');

const REALITY = {
  'scripts/dev.ts': DEV,
  'scripts/check.ts':
    "const { args } = cli({\n  switches: ['--files', '--fast'],\n  valued: ['--from'],\n});\n",
  'CMakePresets.json': JSON.stringify({ configurePresets: [{ name: 'dev' }, { name: 'asan' }] }),
  'engine/src/real.cpp': '',
  'engine/include/engine/real.hpp': '',
};

async function findings(docs: Record<string, string>) {
  const fx = await fixture({ ...REALITY, ...docs });
  try {
    return await run(fx.root);
  } finally {
    fx.dispose();
  }
}

describe('agent-docs', () => {
  it('holds CLAUDE.md to what every session can afford', async () => {
    const both = (text: string) => ({ 'CLAUDE.md': text, 'AGENTS.md': text });
    expect(await findings(both('x'.repeat(ROOT_CHARS)))).toEqual([]);
    const [over] = await findings(both('x'.repeat(ROOT_CHARS + 1)));
    expect(over?.message).toContain(`${ROOT_CHARS + 1} characters`);
  });

  it('holds AGENTS.md to be CLAUDE.md, as a link, or as what a checkout without links makes of one', async () => {
    const said = async (docs: Record<string, string>) => (await findings(docs)).map((f) => f.file);
    expect(await said({ 'CLAUDE.md': 'Rules.\n', 'AGENTS.md': 'Rules.\n' })).toEqual([]);
    expect(await said({ 'CLAUDE.md': 'Rules.\n', 'AGENTS.md': 'CLAUDE.md' })).toEqual([]);
    expect(await said({ 'CLAUDE.md': 'Rules.\n', 'AGENTS.md': 'Other rules.\n' })).toEqual([
      'AGENTS.md',
    ]);
    expect(await said({ 'CLAUDE.md': 'Rules.\n' })).toEqual(['AGENTS.md']);
  });

  it('holds each agent, command and skill to its budget, and its frontmatter to YAML', async () => {
    const head = (more: string) => `---\ndescription: Does it\n${more}---\n`;
    const good = {
      '.claude/README.md': 'No frontmatter here.\n',
      '.claude/agents/one-dev.md': head('name: one-dev\n'),
      '.claude/commands/go.md': head("argument-hint: '[what]'\n") + 'x\n'.repeat(20),
      '.claude/skills/build/SKILL.md': head('name: build\n'),
    };
    expect(await findings(good)).toEqual([]);
    const messages = async (path: string, text: string) =>
      (await findings({ [path]: text })).map((f) => f.message).join('\n');
    // YAML reads the second `: ` as a mapping in a mapping, and a reader that is strict drops the file.
    const colon = '---\nname: build\ndescription: Build it. Triggers: build, test\n---\n';
    expect(await messages('.claude/skills/build/SKILL.md', colon)).toContain('is no YAML');
    // `[what]` unquoted is a list.
    const list = head('argument-hint: [what]\n');
    expect(await messages('.claude/commands/go.md', list)).toContain('argument-hint');
    expect(await messages('.claude/agents/one-dev.md', head('name: two\n'))).toContain("'two'");
    expect(await messages('.claude/agents/one-dev.md', 'You own it.\n')).toContain('frontmatter');
    const long = head('') + 'x\n'.repeat(40);
    expect(await messages('.claude/commands/go.md', long)).toContain('budget of 30');
  });

  it('reads a file that a Windows editor saved with CRLF as git will store it', async () => {
    const text =
      '---\ndescription: Does it\n---\n\n```bash\nbin/dev asan   # not bin/dev nope\n```\n';
    const crlf = (of: string) => ({ '.claude/commands/go.md': of.replaceAll('\n', '\r\n') });
    expect(await findings(crlf(text))).toEqual([]);
    // Read, not passed over.
    const bad = await findings(crlf(text.replace('description', 'title')));
    expect(bad.map((f) => f.message).join()).toContain('no description');
  });

  it('flags a bin/dev subcommand that does not exist, naming the real ones', async () => {
    const [f, ...rest] = await findings({ 'AGENTS.md': 'Run `bin/dev fuzz` now.\n' });
    expect(rest).toEqual([]);
    expect(f?.file).toBe('AGENTS.md');
    expect(f?.line).toBe(1);
    expect(f?.message).toContain('`bin/dev fuzz`');
    expect(f?.message).toContain('asan, build, tsan');
  });

  it('reads CLAUDE.md, once, whatever stands for it as AGENTS.md', async () => {
    const text = 'Rules.\nRun `bin/dev fuzz` now.\n';
    const at = async (docs: Record<string, string>, link = false) => {
      const fx = await fixture({ ...REALITY, ...docs });
      try {
        if (link) symlinkSync('CLAUDE.md', `${fx.root}/AGENTS.md`);
        return (await run(fx.root)).map(({ file, line }) => `${file}:${line}`);
      } finally {
        fx.dispose();
      }
    };
    expect(await at({ 'CLAUDE.md': text, 'AGENTS.md': 'CLAUDE.md' })).toEqual(['CLAUDE.md:2']);
    expect(await at({ 'CLAUDE.md': text, 'AGENTS.md': text })).toEqual(['CLAUDE.md:2']);
    if (process.platform !== 'win32')
      expect(await at({ 'CLAUDE.md': text }, true)).toEqual(['CLAUDE.md:2']);
  });

  it('accepts real subcommands and placeholders; a usage elsewhere is not a subcommand', async () => {
    expect(
      await findings({
        'AGENTS.md': '`bin/dev build dev` `bin/dev tsan [regex]` `bin/dev <sub>` `bin/dev`\n',
      }),
    ).toEqual([]);
    expect(await findings({ 'AGENTS.md': '`bin/dev nested`\n' })).toHaveLength(1);
  });

  it('checks fenced blocks for commands, ignoring trailing comments', async () => {
    const out = await findings({
      'docs/a.md': '```bash\nbin/dev asan   # bin/dev nope\nbin/dev gone\n```\n',
    });
    expect(out.map((f) => f.line)).toEqual([3]);
  });

  it('flags a bin/dev build preset that does not exist', async () => {
    const [f] = await findings({ 'docs/a.md': 'Use `bin/dev build msan`.\n' });
    expect(f?.message).toContain('`bin/dev build msan`');
    expect(f?.message).toContain('asan, dev');
  });

  it('flags a bin/check flag scripts/check.ts does not read', async () => {
    const out = await findings({
      'docs/a.md': '`bin/check --files a.cpp` ok, `bin/check --everything` not.\n',
    });
    expect(out).toHaveLength(1);
    expect(out[0]?.message).toContain('--everything');
    expect(out[0]?.message).toContain('--fast, --files');
  });

  it('flags --preset names missing from CMakePresets.json', async () => {
    const out = await findings({
      'docs/a.md':
        '`cmake --preset dev` fine; `ctest --preset msan` and `--preset=tsan` are not.\n',
    });
    expect(out.map((f) => f.message.match(/--preset (\w+)/)?.[1])).toEqual(['msan', 'tsan']);
  });

  it('flags a backticked repo path that does not exist, stripping :line', async () => {
    const out = await findings({
      'docs/a.md': '`engine/src/real.cpp:12` ok. `engine/src/gone.cpp:12-20` gone.\n',
    });
    expect(out).toHaveLength(1);
    expect(out[0]?.message).toContain('`engine/src/gone.cpp:12-20`');
  });

  it('resolves include paths and doc-relative paths', async () => {
    expect(
      await findings({
        'docs/engine/a.md': '`engine/real.hpp` `engine/real.hpp:3`\n',
        'docs/engine/perf.md': '',
        'docs/spec.md': '`engine/perf.md`\n',
      }),
    ).toEqual([]);
  });

  it('ignores globs, unknown top-level dirs, build output, and other repos', async () => {
    expect(
      await findings({
        'docs/a.md':
          '`engine/src/*.cpp` `foo/bar.cpp` `build/dev/x.json`; dz `engine/gone.cpp` is developerz.ai\n',
        'docs/engine/dz-cutover.md': '`engine/elsewhere.ts`\n',
      }),
    ).toEqual([]);
  });

  // A checkout under .claude/worktrees/ is another branch: its docs are not this
  // tree's claims, and scanning every copy made the guard slower per agent.
  it('never reads agent worktrees or their quarantine', async () => {
    expect(
      await findings({
        '.claude/worktrees/a/.claude/README.md': '`bin/dev nope`\n',
        '.claude/worktrees/a/docs/x.md': '`bin/dev nope`\n',
        '.claude/worktrees-quarantine/b/.claude/agents/x.md': '`bin/dev nope`\n',
      }),
    ).toEqual([]);
  });

  it('skips docs/plans and CHANGELOG', async () => {
    expect(
      await findings({
        'docs/plans/p.md': '`bin/dev nope` `engine/gone.cpp`\n',
        'docs/CHANGELOG.md': '`bin/dev nope`\n',
        'docs/changelog/1.0.0.md': '`bin/dev nope`\n',
      }),
    ).toEqual([]);
  });

  it('passes the real tree', async () => {
    expect(await run()).toEqual([]);
  });
});
