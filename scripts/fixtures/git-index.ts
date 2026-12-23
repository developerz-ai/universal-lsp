#!/usr/bin/env bun
/**
 * Regenerates the index files `engine_git_index_test` reads, with real `git`, and what
 * `git ls-files` says is in each. DEV-TIME ONLY: neither the engine (ADR 0003) nor its
 * test runs git.
 *
 * Each `tests/engine/workspace/fixtures/git-index/<name>/` is what the engine opens of a
 * git directory: `config`, `index` and the `sharedindex.*` a split one names. `expected`
 * has a line per path on disk: `file <path>` or `submodule <path>`. Entries are made
 * from object ids, not from files, so no time or inode of this machine is in them.
 *
 *   bun run scripts/fixtures/git-index.ts
 */
import { cpSync, mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { cli } from '../lib/cli.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';

const DIR = join(REPO_ROOT, 'tests/engine/workspace/fixtures/git-index');

const PATHS = [
  'README.md',
  'deps.md',
  'deps/a.c',
  'deps/deep/b.c',
  'deps/deep/c.c',
  'deps0',
  'src/caf\u00e9 \u{1f600}.ts',
  'src/deps/a.ts',
  'src/deps/b.ts',
  'vendor/lib/x.go',
];

type Git = (args: string[], input?: string) => string;

interface Variant {
  init?: string[];
  build: (git: Git, blob: string) => void;
}

const add = (git: Git, blob: string, paths: string[], mode = '100644') =>
  git(
    ['update-index', '--add', '--index-info'],
    paths.map((p) => `${mode} ${blob}\t${p}\n`).join(''),
  );

const commit = (git: Git) =>
  git(['update-ref', 'HEAD', git(['commit-tree', '-m', 'x', git(['write-tree']).trim()]).trim()]);

const VARIANTS: Record<string, Variant> = {
  'format-2': { build: (git, blob) => add(git, blob, PATHS) },
  'format-3': {
    build: (git, blob) => {
      add(git, blob, PATHS);
      // `git add -N`: an extended flag, which only formats 3 and 4 have.
      writeFileSync(join(git(['rev-parse', '--show-toplevel']).trim(), 'src-new.ts'), 'x');
      git(['add', '-N', 'src-new.ts']);
    },
  },
  'format-4': {
    build: (git, blob) => {
      add(git, blob, PATHS);
      git(['update-index', '--index-version', '4']);
    },
  },
  sha256: { init: ['--object-format=sha256'], build: (git, blob) => add(git, blob, PATHS) },
  conflict: {
    build: (git, blob) => {
      add(git, blob, PATHS);
      const stages = [1, 2, 3].map((n) => `100644 ${blob} ${n}\tsrc/deps/b.ts\n`).join('');
      git(['update-index', '--index-info'], `0 ${'0'.repeat(40)}\tsrc/deps/b.ts\n${stages}`);
    },
  },
  links: {
    build: (git, blob) => {
      add(git, blob, PATHS);
      add(git, blob, ['deps/link.c'], '120000');
      commit(git);
      add(git, git(['rev-parse', 'HEAD']).trim(), ['extern/lib'], '160000');
    },
  },
  split: {
    build: (git, blob) => {
      add(git, blob, PATHS);
      git(['update-index', '--split-index']);
      git(['update-index', '--force-remove', 'deps/deep/b.c']);
      git(['update-index', '--force-remove', 'src/deps/a.ts']);
      add(git, blob, ['aa.c', 'src/deps/new.ts']);
      const other = git(['hash-object', '-w', '--stdin'], 'other\n').trim();
      add(git, other, ['vendor/lib/x.go']); // replaced: an entry without a path
    },
  },
  sparse: {
    build: (git, blob) => {
      add(git, blob, PATHS);
      commit(git);
      git(['sparse-checkout', 'set', '--cone', '--sparse-index', 'src']);
    },
  },
};

function generate(name: string, variant: Variant): void {
  using scratch = scratchDir('ulsp-git-index-');
  const env = {
    PATH: process.env.PATH ?? '',
    HOME: scratch.dir,
    GIT_CONFIG_NOSYSTEM: '1',
    GIT_AUTHOR_NAME: 'a',
    GIT_AUTHOR_EMAIL: 'a@example.com',
    GIT_AUTHOR_DATE: '2026-01-01T00:00:00Z',
    GIT_COMMITTER_NAME: 'a',
    GIT_COMMITTER_EMAIL: 'a@example.com',
    GIT_COMMITTER_DATE: '2026-01-01T00:00:00Z',
  };
  const root = join(scratch.dir, 'repo');
  mkdirSync(root);
  const git: Git = (args, input) => {
    const p = Bun.spawnSync(['git', ...args], {
      cwd: root,
      env,
      stdin: input === undefined ? undefined : Buffer.from(input),
    });
    if (p.exitCode !== 0) {
      throw new Error(`git ${args.join(' ')} failed for ${name}: ${p.stderr.toString()}`);
    }
    return p.stdout.toString();
  };
  git(['init', '-q', ...(variant.init ?? [])]);
  variant.build(git, git(['hash-object', '-w', '--stdin'], 'x\n').trim());

  const out = join(DIR, name);
  rmSync(out, { recursive: true, force: true });
  mkdirSync(out, { recursive: true });
  const state = join(root, '.git');
  for (const file of readdirSync(state)) {
    if (file === 'index' || file.startsWith('sharedindex.'))
      cpSync(join(state, file), join(out, file));
  }
  writeFileSync(join(out, 'config'), readFileSync(join(state, 'config')));
  // -t marks what a sparse checkout left off the disk with an S.
  const expected = new Set<string>();
  for (const line of git(['ls-files', '-s', '-t', '-z', '--sparse']).split('\0').filter(Boolean)) {
    const [, tag, mode, path] = /^(\S) (\d+) \S+ \d\t(.*)$/s.exec(line) ?? [];
    if (tag !== 'S' && mode === '160000') expected.add(`submodule ${path}`);
    if (tag !== 'S' && mode?.startsWith('100')) expected.add(`file ${path}`);
  }
  writeFileSync(join(out, 'expected'), `${[...expected].join('\n')}\n`);
  console.log(`${name}: ${expected.size} paths`);
}

if (import.meta.main) {
  cli({
    usage: 'bun run scripts/fixtures/git-index.ts',
    about: 'Rewrite the git index fixtures, and what real git says each one tracks.',
  });
  for (const [name, variant] of Object.entries(VARIANTS)) generate(name, variant);
}
