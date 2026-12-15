#!/usr/bin/env bun
/**
 * Regenerates the gitignore golden expectations with the real `git check-ignore`.
 * DEV-TIME ONLY: the engine never runs git (ADR 0003), and neither does its
 * test — engine_gitignore_golden_test reads the checked-in `.expected` files.
 *
 * Each `tests/engine/workspace/fixtures/gitignore/<name>.case` declares files and
 * queries (format: tests/engine/workspace/gitignore_golden_test.cpp). This
 * script materialises the case in a throwaway repo with HOME, XDG_CONFIG_HOME
 * and the system config isolated, asks git, and writes `<name>.expected`.
 *
 *   bun run scripts/fixtures/gitignore-golden.ts
 */
import { appendFileSync, mkdirSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { cli } from '../lib/cli.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';

const DIR = join(REPO_ROOT, 'tests/engine/workspace/fixtures/gitignore');

export interface GoldenCase {
  files: Array<{ path: string; content: string }>;
  queries: string[];
}

/** `=== file <path>` takes the following lines verbatim; `=== bytes <path>` takes
 *  JSON string literals, one per line, concatenated (for CR, BOM, trailing spaces);
 *  `=== query` lists paths, a trailing '/' meaning a directory, a line starting
 *  with '"' being a JSON string (for a path editors would trim). */
export function parseCase(text: string): GoldenCase {
  const out: GoldenCase = { files: [], queries: [] };
  let mode: 'none' | 'file' | 'bytes' | 'query' = 'none';
  for (const line of text.split('\n')) {
    const header = /^=== (file|bytes|query)(?: (.+))?$/.exec(line);
    if (header) {
      mode = header[1] as 'file' | 'bytes' | 'query';
      if (mode !== 'query') out.files.push({ path: header[2] ?? '', content: '' });
      continue;
    }
    const file = out.files.at(-1);
    if (mode === 'file' && file) file.content += `${line}\n`;
    if (mode === 'bytes' && file && line.trim() !== '') file.content += JSON.parse(line) as string;
    if (mode === 'query' && line !== '') {
      out.queries.push(line.startsWith('"') ? (JSON.parse(line) as string) : line);
    }
  }
  return out;
}

function git(cwd: string, env: Record<string, string>, args: string[], input?: string): string {
  const p = Bun.spawnSync(['git', ...args], {
    cwd,
    env,
    stdin: input === undefined ? undefined : Buffer.from(input),
  });
  // check-ignore exits 1 when nothing is ignored; anything else is a real failure.
  if (p.exitCode !== 0 && !(args[0] === 'check-ignore' && p.exitCode === 1)) {
    throw new Error(`git ${args.join(' ')} failed in ${cwd}: ${p.stderr.toString()}`);
  }
  return p.stdout.toString();
}

function generate(name: string): void {
  const golden = parseCase(readFileSync(join(DIR, `${name}.case`), 'utf8'));
  using scratch = scratchDir('ulsp-gitignore-golden-');
  const home = join(scratch.dir, 'home');
  const root = join(scratch.dir, 'repo');
  mkdirSync(home);
  mkdirSync(root);
  const env = {
    PATH: process.env.PATH ?? '',
    HOME: home,
    GIT_CONFIG_NOSYSTEM: '1',
  };
  git(root, env, ['init', '-q']);
  for (const { path, content } of golden.files) {
    if (path === '.git/config') {
      appendFileSync(join(root, path), content);
      continue;
    }
    const target = path.startsWith('HOME/') ? join(home, path.slice(5)) : join(root, path);
    mkdirSync(dirname(target), { recursive: true });
    writeFileSync(target, content);
  }
  for (const q of golden.queries) {
    if (q.endsWith('/')) {
      mkdirSync(join(root, q), { recursive: true });
    } else {
      mkdirSync(dirname(join(root, q)), { recursive: true });
      if (!golden.files.some((f) => f.path === q)) writeFileSync(join(root, q), '');
    }
  }
  const asked = golden.queries.map((q) => q.replace(/\/$/, ''));
  // -z: NUL-separated both ways. Without it git C-quotes a path holding a
  // backslash or a non-ASCII byte, and the quoted form matches no query.
  const ignored = new Set(
    git(root, env, ['check-ignore', '--no-index', '--stdin', '-z'], `${asked.join('\0')}\0`)
      .split('\0')
      .filter(Boolean),
  );
  const lines = golden.queries.map(
    (q, i) => `${ignored.has(asked[i] ?? '') ? 'ignored' : 'kept'} ${q}`,
  );
  writeFileSync(join(DIR, `${name}.expected`), `${lines.join('\n')}\n`);
  console.log(`${name}: ${ignored.size}/${golden.queries.length} ignored`);
}

if (import.meta.main) {
  cli({
    usage: 'bun run scripts/fixtures/gitignore-golden.ts',
    about: 'Rewrite the gitignore golden expectations with what real git answers.',
  });
  for (const entry of readdirSync(DIR).sort()) {
    if (entry.endsWith('.case')) generate(entry.slice(0, -'.case'.length));
  }
}
