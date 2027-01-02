/**
 * What the public pages promise about a release is what the release recipe does: the oldest
 * systems, the CPUs, the targets. And no public page writes a version into a command, where it is
 * stale one release later.
 */
import { describe, expect, it } from 'bun:test';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT, trackedFiles } from '../lib/git.ts';
import { TARGETS } from './package.ts';

const read = (path: string) => Bun.file(`${REPO_ROOT}/${path}`).text();
const one = (text: string, pattern: RegExp): string => {
  const value = text.match(pattern)?.[1];
  if (value === undefined) throw new Error(`no ${pattern} in the text`);
  return value;
};

describe('the platforms stability.md promises', async () => {
  const page = await read('docs/engine/stability.md');
  const table = page.slice(page.indexOf('## Platforms'), page.indexOf('## From 0.x'));

  it('are the release targets, each with a row', () => {
    const rows = table.split('\n').filter((line) => line.startsWith('| `'));
    const named = rows.flatMap((row) =>
      [...(row.split('|')[1] ?? '').matchAll(/`([^`]+)`/g)].map((m) => m[1] as string),
    );
    expect(named.sort()).toEqual([...TARGETS].sort());
  });

  it('name the macOS the binary is built for, and install.sh refuses an older one', async () => {
    const presets = (await Bun.file(`${REPO_ROOT}/CMakePresets.json`).json()).configurePresets;
    const preset = presets.find((p: { name: string }) => p.name === 'release-static');
    const target: string = preset.cacheVariables.CMAKE_OSX_DEPLOYMENT_TARGET;
    expect(one(table, /macOS (\d+\.\d+) or later/)).toBe(target);
    const major = target.split('.')[0] as string;
    expect(one(await read('scripts/install/install.sh'), /^macos_minimum=(\d+)$/m)).toBe(major);
    for (const page of ['README.md', 'packages/npm/ulsp/README.md']) {
      expect(one(await read(page), /macOS (\d+) or later/)).toBe(major);
    }
  });

  it('name the CPUs the recipe compiles for, and the libc it links', async () => {
    const recipe = await read('cmake/ReleaseStatic.cmake');
    const march = [...recipe.matchAll(/set\(_ulsp_march ([\w-]+)\)/g)].map((m) => m[1] as string);
    expect(march).toHaveLength(2);
    for (const cpu of march) expect(table.toLowerCase()).toContain(cpu);
    const alpine = one(await read('docker/release.Dockerfile'), /alpine:(\d+\.\d+)/);
    expect(table.match(/Alpine (\d+\.\d+)/g)).toEqual([`Alpine ${alpine}`, `Alpine ${alpine}`]);
  });

  it('name the Node the npm launcher needs', async () => {
    const npm = await Bun.file(`${REPO_ROOT}/packages/npm/ulsp/package.json`).json();
    const node = one(npm.engines.node, /^>=(\d+)$/);
    for (const text of [table, await read('README.md')]) {
      expect(one(text, /Node (\d+)/)).toBe(node);
    }
  });
});

/** The pages a user or an agent reads to install, configure or call ulsp. */
const pages = await trackedFiles([
  'README.md',
  'SECURITY.md',
  'CONTRIBUTING.md',
  'docs/engine/*.md',
  'docs/plugins/*.md',
  'packages/npm/*.md',
  'packaging/*.md',
  '.github/release-notes/ulsp.md',
]);

describe('the public pages', () => {
  it('write X.Y.Z or latest where a command takes a version', async () => {
    expect(pages.length).toBeGreaterThan(20);
    const pinned = [
      /releases\/download\/v\d/,
      /ghcr\.io\/developerz-ai\/ulsp:v?\d/,
      /@developerz\.ai\/ulsp@\d+\.\d/,
      /ulsp[_-]\d+\.\d+\.\d+[_-]/,
      /--(?:version|tag) v?\d/,
    ];
    // The runbook of one release names it.
    const isTheRunbook = (page: string, line: string) =>
      page === 'docs/engine/releasing.md' && line.includes('1.0.0');
    const stale: string[] = [];
    for (const page of pages) {
      for (const [i, line] of (await read(page)).split('\n').entries()) {
        if (pinned.some((p) => p.test(line)) && !isTheRunbook(page, line))
          stale.push(`${page}:${i + 1}: ${line.trim()}`);
      }
    }
    expect(stale).toEqual([]);
  });

  it('name only environment variables something reads', async () => {
    const grep = await run(
      [
        ...['git', 'grep', '-hoE', 'ULSP_[A-Z0-9_]+', '--'],
        ...['engine', 'daemon', 'cli', 'analysis', 'cmake', 'tests', 'scripts', 'bench'],
        ...['docker', '.github/workflows', 'CMakeLists.txt', 'CMakePresets.json'],
      ],
      REPO_ROOT,
    );
    expect(grep.code).toBe(0);
    const used = new Set(grep.stdout.split('\n'));
    const unknown: string[] = [];
    for (const page of pages) {
      for (const [name] of (await read(page)).matchAll(/\bULSP_[A-Z0-9_]+\b/g)) {
        if (!used.has(name)) unknown.push(`${page}: ${name}`);
      }
    }
    expect(unknown).toEqual([]);
  });

  it('name only workflows and settings files that exist', async () => {
    const files = new Set(
      (await trackedFiles(['*.yml', '**/*.yml'])).map((path) => path.split('/').at(-1)),
    );
    files.add('package.yml'); // a user's own: what makes a directory a package of Packwerk
    const docs = await trackedFiles(['*.md', '.claude/**/*.md', 'docs/**/*.md', 'docs/**/*.yml']);
    const gone: string[] = [];
    for (const page of docs.filter((path) => !/CHANGELOG\.md$|^docs\/changelog\//.test(path))) {
      for (const [name] of (await read(page)).matchAll(/(?<![\w.*-])[a-z][\w-]*\.yml\b/g)) {
        if (!files.has(name)) gone.push(`${page}: ${name}`);
      }
    }
    expect(gone).toEqual([]);
  });
});
