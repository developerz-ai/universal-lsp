import { describe, expect, it } from 'bun:test';
import { existsSync, mkdirSync, mkdtempSync, rmSync, symlinkSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { CleanError, removeBuildTree } from './clean.ts';

/** Two checkouts side by side, each with a built `dev` tree. */
function checkouts() {
  const base = mkdtempSync(join(tmpdir(), 'ulsp-clean-'));
  for (const name of ['mine', 'other']) {
    mkdirSync(`${base}/${name}/build/dev`, { recursive: true });
  }
  return { base, mine: `${base}/mine`, other: `${base}/other` };
}

describe('removeBuildTree', () => {
  it('removes one preset tree and reports an absent one', () => {
    const { base, mine } = checkouts();
    try {
      expect(removeBuildTree(mine, 'build/dev')).toBe(true);
      expect(existsSync(`${mine}/build/dev`)).toBe(false);
      expect(existsSync(`${mine}/build`)).toBe(true);
      expect(removeBuildTree(mine, 'build/dev')).toBe(false);
    } finally {
      rmSync(base, { recursive: true, force: true });
    }
  });

  it("refuses a preset under a symlinked build/ — the tree is another checkout's", () => {
    const { base, mine, other } = checkouts();
    try {
      rmSync(`${mine}/build`, { recursive: true });
      symlinkSync(`${other}/build`, `${mine}/build`);

      expect(() => removeBuildTree(mine, 'build/dev')).toThrow(CleanError);
      expect(() => removeBuildTree(mine, 'build/dev')).toThrow(/build is a symlink to .*other/);
      expect(existsSync(`${other}/build/dev`)).toBe(true);
    } finally {
      rmSync(base, { recursive: true, force: true });
    }
  });

  it('--all on a symlinked build/ removes the link, never its target', () => {
    const { base, mine, other } = checkouts();
    try {
      rmSync(`${mine}/build`, { recursive: true });
      symlinkSync(`${other}/build`, `${mine}/build`);

      expect(removeBuildTree(mine, 'build')).toBe(true);
      expect(existsSync(`${mine}/build`)).toBe(false);
      expect(existsSync(`${other}/build/dev`)).toBe(true);
    } finally {
      rmSync(base, { recursive: true, force: true });
    }
  });

  it('refuses anything but build or one directory directly under it', () => {
    const { base, mine, other } = checkouts();
    try {
      // A preset is named in a file anyone can edit; its name is not a path.
      for (const rel of [
        'build/../../other',
        'build/..',
        'build/.',
        'build/dev/x',
        'build/',
        '..',
      ]) {
        expect(() => removeBuildTree(mine, rel)).toThrow(CleanError);
      }
      expect(() => removeBuildTree(mine, 'build/../../other')).toThrow(
        /"build\/\.\.\/\.\.\/other" is not build or build\/<preset>/,
      );
      expect(existsSync(`${other}/build/dev`)).toBe(true);
      expect(existsSync(`${mine}/build/dev`)).toBe(true);
    } finally {
      rmSync(base, { recursive: true, force: true });
    }
  });
});
