import { describe, expect, it } from 'bun:test';

import { UNKNOWN_BASE } from './affected.ts';
import type { DonorRun } from './donor-runs.ts';
import { judgedTree } from './judged-tree.ts';

const BASE = 'e'.repeat(40);
const donor = (id: number, green = true): DonorRun => ({ id, sha: `sha${id}`, green });
/** What a commit's merge into BASE gives: a tree named after the commit. */
const merged = async (sha: string): Promise<string | undefined> => `tree-of-${sha}`;
const proof = (id: number, base = BASE) => `verified-tree-tree-of-sha${id}-${base}`;

/** Runs `runs`, each with the artifacts `held` gives it; returns the answer and who was asked. */
async function ask(
  runs: readonly DonorRun[],
  held: Record<number, string[]>,
  { base = BASE, merge = merged, since = async (_: string) => ['engine/src/a.cpp'] } = {},
) {
  const asked: number[] = [];
  const api = async (path: string) => {
    const [, id, name] =
      /^repos\/o\/r\/actions\/runs\/(\d+)\/artifacts\?name=([^&]+)&/.exec(path) ?? [];
    asked.push(Number(id));
    // As GitHub does: only the artifacts of that very name.
    return {
      artifacts: (held[Number(id)] ?? []).filter((n) => n === name).map((n) => ({ name: n })),
    };
  };
  return { judged: await judgedTree(api, 'o/r', base, runs, merge, since), asked };
}

describe('what an earlier push of a pull request proved', () => {
  it('is the tree of its newest green run over the same base', async () => {
    const { judged, asked } = await ask([donor(44), donor(43)], {
      44: [proof(44)],
      43: [proof(43)],
    });
    expect(judged).toEqual({ run: 44, tree: 'tree-of-sha44', since: ['engine/src/a.cpp'] });
    expect(asked).toEqual([44]);
  });

  it('is an older one when the newest is red, still runs, or proved nothing', async () => {
    const { judged, asked } = await ask([donor(45, false), donor(44), donor(43)], {
      45: [proof(45)],
      43: [proof(43)],
    });
    expect(judged).toMatchObject({ run: 43, tree: 'tree-of-sha43' });
    expect(asked).toEqual([44, 43]);
  });

  it('is not what another planner let pass: it may have left out a lane that this one runs', async () => {
    const given = { 44: [proof(44)], 43: [proof(43)] };
    for (const file of [
      '.github/workflows/ci.yml',
      'bunfig.toml',
      'scripts/changed.ts',
      'scripts/lib/affected.ts',
      UNKNOWN_BASE,
    ]) {
      const since = async () => ['docs/spec.md', file];
      const { judged } = await ask([donor(44), donor(43)], given, { since });
      expect({ file, judged }).toEqual({ file, judged: undefined });
    }
    // The planner was changed and changed back: what it let pass before that stands.
    const since = async (tree: string) =>
      tree === 'tree-of-sha44' ? ['scripts/lib/affected.ts'] : ['docs/spec.md'];
    const { judged } = await ask([donor(44), donor(43)], given, { since });
    expect(judged).toEqual({ run: 43, tree: 'tree-of-sha43', since: ['docs/spec.md'] });
  });

  it('is nothing once main moved on: the run was over another base', async () => {
    const { judged } = await ask([donor(44)], { 44: [proof(44, 'f'.repeat(40))] });
    expect(judged).toBeUndefined();
  });

  it("is nothing for a tree that is not the one the commit's merge gives", async () => {
    // The run says what it checked out; a name that differs is a merge this is not.
    const { judged } = await ask([donor(44)], { 44: [proof(43)] });
    expect(judged).toBeUndefined();
  });

  it('is nothing for a commit that no longer merges, without a run, and without a base', async () => {
    const conflicts = async () => undefined;
    const given = { 44: [proof(44)] };
    expect(await ask([donor(44)], given, { merge: conflicts })).toEqual({
      judged: undefined,
      asked: [],
    });
    expect(await ask([], given)).toEqual({ judged: undefined, asked: [] });
    expect(await ask([donor(44)], given, { base: '' })).toEqual({ judged: undefined, asked: [] });
  });
});
