import { describe, expect, it } from 'bun:test';

import { mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { buildHash, copySources } from './build-hash.ts';

const RELEASE = 'docker/release.Dockerfile';
const CI = 'docker/ci.Dockerfile';

describe('image build hash', () => {
  it('reads context sources from COPY lines and ignores copies between stages', () => {
    const dockerfile = [
      'FROM a AS build',
      'COPY CMakeLists.txt CMakePresets.json ./',
      'COPY --chown=1:1 engine/ engine',
      'COPY cli \\',
      '     daemon \\',
      '     /src/',
      'COPY --from=build /out/ulsp /ulsp',
      'RUN echo COPY not-a-source /x',
    ].join('\n');
    expect(copySources(dockerfile)).toEqual([
      'CMakeLists.txt',
      'CMakePresets.json',
      'cli',
      'daemon',
      'engine',
    ]);
  });

  it('refuses a COPY of the whole context or a glob: the hash could not name its inputs', () => {
    expect(() => copySources('COPY . /src')).toThrow(/whole context/);
    expect(() => copySources('COPY ./ /src')).toThrow(/whole context/);
    expect(() => copySources('COPY *.txt /src/')).toThrow(/glob/);
  });

  // Stability (same tree, same hash) is the revert case of the worktree test
  // below, on a small repository: hashing this whole tree twice was most of
  // this file's cost under a loaded gate.
  it('names the release image by 16 hex characters, distinct from the toolchain image', async () => {
    const release = await buildHash(RELEASE);
    expect(release).toMatch(/^[0-9a-f]{16}$/);
    expect(await buildHash(CI)).not.toBe(release);
  });

  it('sees the worktree, not the index: an edit, a new file, a revert and a deletion all count', async () => {
    // Untouched tracked files take their blob id from the index; this pins that
    // the shortcut never hides an unstaged edit or an untracked file.
    const root = mkdtempSync(join(tmpdir(), 'build-hash-'));
    try {
      const git = async (...args: string[]) => {
        const r = await run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', ...args], root);
        expect(r.code).toBe(0);
      };
      await git('init', '-q');
      writeFileSync(join(root, 'Dockerfile'), 'FROM scratch\nCOPY src /src\n');
      writeFileSync(join(root, '.dockerignore'), '*\n!src\n');
      writeFileSync(join(root, 'src.txt'), 'unrelated');
      await Bun.write(join(root, 'src', 'a.c'), 'int a;\n');
      await git('add', '-A');
      await git('commit', '-qm', 'base');
      const base = await buildHash('Dockerfile', root);
      // Spelled as a shell completes it: the same file, the same hash.
      expect(await buildHash('./Dockerfile', root)).toBe(base);

      writeFileSync(join(root, 'src', 'a.c'), 'int b;\n');
      const edited = await buildHash('Dockerfile', root);
      expect(edited).not.toBe(base);

      writeFileSync(join(root, 'src', 'a.c'), 'int a;\n');
      expect(await buildHash('Dockerfile', root)).toBe(base);

      writeFileSync(join(root, 'src', 'b.c'), 'int c;\n');
      const added = await buildHash('Dockerfile', root);
      expect(added).not.toBe(base);

      // Deleted but not staged: the index still lists it, the build context does not.
      rmSync(join(root, 'src', 'a.c'));
      expect([base, added]).not.toContain(await buildHash('Dockerfile', root));
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  it('fails on a Dockerfile that does not exist rather than hashing nothing', async () => {
    await expect(buildHash('docker/absent.Dockerfile')).rejects.toThrow(/no docker\/absent/);
  });

  it('the toolchain image copies nothing, so only its Dockerfile rebuilds it', async () => {
    expect(copySources(await Bun.file(`${REPO_ROOT}/${CI}`).text())).toEqual([]);
  });

  it('.dockerignore admits exactly what the release Dockerfile copies', async () => {
    // Deny-by-default context: a COPY source missing here fails the build; an
    // entry nothing copies ships bytes to the builder that the hash never saw.
    const sources = copySources(await Bun.file(`${REPO_ROOT}/${RELEASE}`).text());
    const ignore = (await Bun.file(`${REPO_ROOT}/.dockerignore`).text())
      .split('\n')
      .map((line) => line.trim())
      .filter((line) => line !== '' && !line.startsWith('#'));
    expect(ignore[0]).toBe('*');
    const admitted = ignore.slice(1).map((line) => {
      expect(line.startsWith('!')).toBe(true);
      return line.slice(1).replace(/\/$/, '');
    });
    expect(admitted.sort()).toEqual(sources);
  });

  it('the release image copies every source-tree path the build configure reads', async () => {
    // engine/CMakeLists.txt reads packaging/minisign.pub at configure time; the
    // image lacked it and every image build failed at configure. Test-only
    // CMakeLists (tests/) are off in the release preset.
    const sources = copySources(await Bun.file(`${REPO_ROOT}/${RELEASE}`).text());
    const listed = await run(['git', 'ls-files', '*CMakeLists.txt', 'cmake/*.cmake'], REPO_ROOT);
    const missing = new Set<string>();
    for (const file of listed.stdout.split('\n').filter((f) => f && !f.startsWith('tests/'))) {
      const text = await Bun.file(`${REPO_ROOT}/${file}`).text();
      for (const [, path] of text.matchAll(/\$\{(?:PROJECT|CMAKE)_SOURCE_DIR\}\/([\w./-]+)/g)) {
        const clean = (path as string).replace(/\/$/, '');
        if (!sources.some((s) => clean === s || clean.startsWith(`${s}/`))) {
          missing.add(`${file}: ${clean}`);
        }
      }
    }
    expect([...missing]).toEqual([]);
  });
});
