import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { existsSync, mkdirSync, realpathSync, rmSync, symlinkSync } from 'node:fs';

import { run } from './cmd.ts';
import { scratchDir } from './scratch.ts';
import {
  githubRepoOf,
  inspectWorktrees,
  judge,
  mergedPrsArgv,
  parseWorktrees,
  QUARANTINE,
  removeStale,
  type Worktree,
  type WorktreeFacts,
} from './worktrees.ts';

// A hang guard, not a speed check: these start real processes, and 5 s is not enough
// for them on a machine with a build in every core.
setDefaultTimeout(60_000);

const PORCELAIN = [
  'worktree /repo',
  'HEAD d44b49b9a5d987b1cad5ccdb3d448b06b44f7633',
  'branch refs/heads/main',
  '',
  'worktree /repo/.claude/worktrees/agent-a',
  'HEAD 59467ba678fbd5e0528f8ca835e89fc4f1f54fad',
  'branch refs/heads/feat/parsing',
  'locked claude agent agent-a (pid 405381 start 2254014)',
  '',
  'worktree /repo/.claude/worktrees/agent-b',
  'HEAD f1697e72d86f6c31ebefe2327deb2ed148cc15e7',
  'detached',
  '',
  'worktree /repo/.claude/worktrees/agent\nc',
  'HEAD 5a5c9338a0a530e34a4745f5fd234732e5cf417e',
  'branch refs/heads/fix/x',
  'locked',
  '',
].join('\0');

describe('parseWorktrees', () => {
  it('reads path, head, branch and lock from the porcelain blocks', () => {
    expect(parseWorktrees(PORCELAIN)).toEqual([
      {
        path: '/repo',
        head: 'd44b49b9a5d987b1cad5ccdb3d448b06b44f7633',
        branch: 'main',
        locked: null,
      },
      {
        path: '/repo/.claude/worktrees/agent-a',
        head: '59467ba678fbd5e0528f8ca835e89fc4f1f54fad',
        branch: 'feat/parsing',
        locked: 'claude agent agent-a (pid 405381 start 2254014)',
      },
      {
        path: '/repo/.claude/worktrees/agent-b',
        head: 'f1697e72d86f6c31ebefe2327deb2ed148cc15e7',
        branch: null,
        locked: null,
      },
      // A path with a space, and a lock with no reason: still locked.
      {
        path: '/repo/.claude/worktrees/agent\nc',
        head: '5a5c9338a0a530e34a4745f5fd234732e5cf417e',
        branch: 'fix/x',
        locked: '',
      },
    ]);
  });

  it('returns nothing for empty output', () => {
    expect(parseWorktrees('')).toEqual([]);
  });
});

describe('judge', () => {
  const wt: Worktree = {
    path: '/repo/.claude/worktrees/a',
    head: 'abcdef0123',
    branch: 'feat/x',
    locked: null,
  };
  const facts: WorktreeFacts = {
    current: false,
    merged: false,
    upstreamGone: false,
    mergedPr: null,
    partOfPr: null,
    unclean: null,
  };

  it('a live branch is not stale', () => {
    expect(judge(wt, facts)).toEqual({ stale: false });
  });

  it('merged and clean is stale and removable', () => {
    expect(judge(wt, { ...facts, merged: true })).toEqual({
      stale: true,
      why: 'feat/x is merged into origin/main',
      removable: true,
    });
  });

  it('merged but dirty is never removable — the files exist nowhere else', () => {
    const verdict = judge(wt, { ...facts, merged: true, unclean: 'it has untracked files' });
    expect(verdict).toMatchObject({
      stale: true,
      removable: false,
      blocker: 'it has untracked files',
    });
  });

  it('upstream gone but unmerged is stale, not removable, and names the command', () => {
    const verdict = judge(wt, { ...facts, upstreamGone: true });
    expect(verdict).toMatchObject({
      stale: true,
      why: 'upstream of feat/x is gone',
      removable: false,
    });
    expect(verdict.stale && !verdict.removable && verdict.blocker).toContain(
      'git worktree remove /repo/.claude/worktrees/a',
    );
  });

  it('a squash-merged PR whose head is this HEAD is stale and removable when clean', () => {
    expect(judge(wt, { ...facts, upstreamGone: true, mergedPr: 114 })).toEqual({
      stale: true,
      why: 'feat/x merged as PR #114',
      removable: true,
    });
    expect(judge(wt, { ...facts, mergedPr: 114, unclean: 'it has untracked files' })).toMatchObject(
      { stale: true, removable: false, blocker: 'it has untracked files' },
    );
  });

  it('a locked worktree has a live owner: never stale, even merged and clean', () => {
    expect(judge({ ...wt, locked: '' }, { ...facts, merged: true })).toEqual({ stale: false });
  });

  it('the worktree this process runs in is never stale', () => {
    expect(judge(wt, { ...facts, current: true, merged: true })).toEqual({ stale: false });
  });

  it('takes only PRs merged into main, in the repo origin names, as proof', () => {
    const argv = mergedPrsArgv('developerz-ai/universal-lsp');
    expect(argv[argv.indexOf('--base') + 1]).toBe('main');
    expect(argv[argv.indexOf('--repo') + 1]).toBe('developerz-ai/universal-lsp');
  });

  it('reads owner/name from an https or ssh GitHub remote, and nothing else', () => {
    expect(githubRepoOf('https://github.com/developerz-ai/universal-lsp.git')).toBe(
      'developerz-ai/universal-lsp',
    );
    expect(githubRepoOf('git@github.com:developerz-ai/universal-lsp.git')).toBe(
      'developerz-ai/universal-lsp',
    );
    expect(githubRepoOf('https://gitlab.com/a/b.git')).toBeNull();
    expect(githubRepoOf('https://notgithub.com/developerz-ai/universal-lsp.git')).toBeNull();
    expect(githubRepoOf('git@evil.notgithub.com:a/b.git')).toBeNull();
    expect(githubRepoOf('ssh://git@github.com/a/b.git')).toBe('a/b');
  });

  it('names a detached worktree by its commit', () => {
    const verdict = judge({ ...wt, branch: null }, { ...facts, merged: true });
    expect(verdict.stale && verdict.why).toBe('detached abcdef0 is merged into origin/main');
  });
});

/** A repository with `origin/main` at its one commit; `.gitignore` as given. */
async function repository(gitignore: string) {
  const root = realpathSync(scratchDir('ulsp-worktrees-').dir);
  const git = async (...args: string[]) => {
    const res = await run(
      ['git', '-c', 'user.name=t', '-c', 'user.email=t@example.invalid', ...args],
      root,
    );
    if (res.code !== 0) throw new Error(`git ${args.join(' ')}: ${res.stderr}`);
    return res.stdout;
  };
  await git('init', '--quiet', '--initial-branch=main');
  await Bun.write(`${root}/.gitignore`, gitignore);
  await git('add', '.gitignore');
  await git('commit', '--quiet', '-m', 'base');
  await git('update-ref', 'refs/remotes/origin/main', 'HEAD');
  return { root, git, agents: `${root}/.claude/worktrees`, quarantine: `${root}/${QUARANTINE}` };
}

describe('inspectWorktrees + removeStale, against a real repository', () => {
  it('quarantines the merged clean worktree and keeps the dirty, unmerged and outside ones', async () => {
    const { root, git, agents, quarantine } = await repository('/build/\n');
    try {
      await git('worktree', 'add', '--quiet', '-b', 'merged', `${agents}/merged`);
      await Bun.write(`${agents}/merged/build/dev/a.o`, 'rebuildable\n');
      await git('worktree', 'add', '--quiet', '-b', 'dirty', `${agents}/dirty`);
      await Bun.write(`${agents}/dirty/notes.txt`, 'not committed anywhere\n');
      await git('worktree', 'add', '--quiet', '-b', 'live', `${agents}/live`);
      await git(
        '-C',
        `${agents}/live`,
        'commit',
        '--quiet',
        '--allow-empty',
        '-m',
        'unmerged work',
      );
      await git('worktree', 'add', '--quiet', '-b', 'held', `${agents}/held`);
      await git('worktree', 'lock', `${agents}/held`);
      // Merged and clean, but not an agent worktree: out of scope, never touched.
      await git('worktree', 'add', '--quiet', '-b', 'elsewhere', `${root}/elsewhere`);

      const judged = await inspectWorktrees(root);
      expect(judged.map((j) => [j.worktree.branch, j.verdict.stale]).sort()).toEqual([
        ['dirty', true],
        ['held', false],
        ['live', false],
        ['merged', true],
      ]);

      const removals = await removeStale(root, judged);
      expect(removals.map((r) => [r.path, r.removed, r.failed]).sort()).toEqual([
        [`${agents}/dirty`, false, false],
        [`${agents}/merged`, true, false],
      ]);
      expect(removals.find((r) => r.removed)?.note).toContain(`${quarantine}/merged`);
      expect(existsSync(`${agents}/merged`)).toBe(false);
      // Still a worktree git knows, at its new path: its index and HEAD moved with it.
      expect(await git('worktree', 'list', '--porcelain')).toContain(
        `worktree ${quarantine}/merged\n`,
      );
      expect(await git('-C', `${quarantine}/merged`, 'status', '--porcelain')).toBe('');
      expect(existsSync(`${agents}/dirty/notes.txt`)).toBe(true);
      expect(existsSync(`${agents}/live`)).toBe(true);
      expect(existsSync(`${agents}/held`)).toBe(true);
      expect(existsSync(`${root}/elsewhere`)).toBe(true);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  it('quarantines a squash-merged worktree only while its HEAD is the merged PR head', async () => {
    const { root, git, agents, quarantine } = await repository('');
    try {
      for (const name of ['squashed', 'moved-on']) {
        await git('worktree', 'add', '--quiet', '-b', name, `${agents}/${name}`);
        await git('-C', `${agents}/${name}`, 'commit', '--quiet', '--allow-empty', '-m', 'pr work');
      }
      const head = async (name: string) =>
        (await git('-C', `${agents}/${name}`, 'rev-parse', 'HEAD')).trim();
      await git('commit', '--quiet', '--allow-empty', '-m', 'squash on main');
      const oid = (await git('rev-parse', 'HEAD')).trim();
      await git('update-ref', 'refs/remotes/origin/main', 'HEAD');
      const prs = [
        {
          number: 7,
          headRefName: 'squashed',
          headRefOid: await head('squashed'),
          mergeCommit: { oid },
        },
        {
          number: 8,
          headRefName: 'moved-on',
          headRefOid: await head('moved-on'),
          mergeCommit: { oid },
        },
      ];
      // Work committed after the merge exists nowhere else: that worktree stays.
      await git('-C', `${agents}/moved-on`, 'commit', '--quiet', '--allow-empty', '-m', 'after');

      const judged = await inspectWorktrees(root, prs);
      expect(judged.map((j) => [j.worktree.branch, j.verdict.stale]).sort()).toEqual([
        ['moved-on', false],
        ['squashed', true],
      ]);
      const removals = await removeStale(root, judged, prs);
      expect(removals.map((r) => [r.path, r.removed])).toEqual([[`${agents}/squashed`, true]]);
      expect(removals[0]?.note).toContain('merged as PR #7');
      expect(existsSync(`${quarantine}/squashed`)).toBe(true);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  it('names a workstream that went into a merged PR of another branch, and leaves it', async () => {
    const { root, git, agents } = await repository('');
    try {
      const commit = (dir: string, text: string) =>
        git('-C', dir, 'commit', '--quiet', '--allow-empty', '-m', text);
      for (const name of ['wip-a', 'wip-b', 'whole']) {
        await git('worktree', 'add', '--quiet', '-b', name, `${agents}/${name}`);
        await commit(`${agents}/${name}`, `work of ${name}`);
      }
      // The coordinator merges the workstreams into the branch that becomes the pull request.
      await git('-C', `${agents}/whole`, 'merge', '--quiet', '--no-edit', 'wip-a', 'wip-b');
      const headRefOid = (await git('rev-parse', 'whole')).trim();
      await commit(`${agents}/wip-b`, 'after the merge');
      await git('commit', '--quiet', '--allow-empty', '-m', 'squash on main');
      const oid = (await git('rev-parse', 'HEAD')).trim();
      // One whose commits this clone never fetched proves nothing, and stops nothing.
      const absent = {
        number: 8,
        headRefName: 'x',
        headRefOid: 'f'.repeat(40),
        mergeCommit: { oid },
      };
      const prs = [absent, { number: 9, headRefName: 'whole', headRefOid, mergeCommit: { oid } }];

      const stale = async () =>
        (await inspectWorktrees(root, prs)).map((j) => [j.worktree.branch, j.verdict.stale]).sort();
      expect(await stale()).toEqual([
        ['whole', false],
        ['wip-a', false],
        ['wip-b', false],
      ]);
      await git('update-ref', 'refs/remotes/origin/main', oid);
      expect(await stale()).toEqual([
        ['whole', true],
        ['wip-a', true],
        ['wip-b', false],
      ]);
      const judged = await inspectWorktrees(root, prs);
      const { verdict } = judged.find((j) => j.worktree.branch === 'wip-a') ?? {};
      expect(verdict).toMatchObject({ removable: false, why: 'wip-a is part of merged PR #9' });
      const kept = (await removeStale(root, judged, prs)).filter((r) => !r.removed);
      expect(kept.map((r) => r.path)).toEqual([`${agents}/wip-a`]);
      expect(kept[0]?.note).toContain('PR #9 may have changed or reverted its work');
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  it('keeps a worktree when its squash merge leaves origin/main after inspection', async () => {
    const { root, git, agents } = await repository('');
    try {
      await git('worktree', 'add', '--quiet', '-b', 'topic', `${agents}/topic`);
      await git('-C', `${agents}/topic`, 'commit', '--quiet', '--allow-empty', '-m', 'topic');
      const headRefOid = (await git('rev-parse', 'topic')).trim();
      await git('commit', '--quiet', '--allow-empty', '-m', 'squash on main');
      const oid = (await git('rev-parse', 'HEAD')).trim();
      await git('update-ref', 'refs/remotes/origin/main', 'HEAD');
      const prs = [{ number: 7, headRefName: 'topic', headRefOid, mergeCommit: { oid } }];
      const inspected = await inspectWorktrees(root, prs);
      expect(inspected[0]?.verdict).toMatchObject({ stale: true, removable: true });

      await git('update-ref', 'refs/remotes/origin/main', 'HEAD^');
      expect((await inspectWorktrees(root, prs))[0]?.verdict).toEqual({ stale: false });
      expect((await removeStale(root, inspected, prs))[0]?.removed).toBe(false);
      expect(existsSync(`${agents}/topic`)).toBe(true);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  it('loses no ignored file, whatever its directory is called', async () => {
    // `git worktree remove` deletes ignored files without asking, and no name
    // proves a file is build output: all of these are one person's only copy.
    const { root, git, agents, quarantine } = await repository('/build/\n/tmp/\n.env\n*.local\n');
    const authored = ['build/notes.local', 'build/dev/plan.md', 'tmp/note.md', '.env'];
    try {
      await git('worktree', 'add', '--quiet', '-b', 'merged', `${agents}/merged`);
      for (const rel of authored) await Bun.write(`${agents}/merged/${rel}`, `only copy: ${rel}\n`);

      const removals = await removeStale(root, await inspectWorktrees(root));
      expect(removals.map((r) => [r.removed, r.failed])).toEqual([[true, false]]);
      for (const rel of authored) {
        expect(await Bun.file(`${quarantine}/merged/${rel}`).text()).toBe(`only copy: ${rel}\n`);
      }
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  it('loses no ignored file written after the worktree was judged', async () => {
    const { root, git, agents, quarantine } = await repository('.env\n');
    try {
      await git('worktree', 'add', '--quiet', '-b', 'merged', `${agents}/merged`);
      const judged = await inspectWorktrees(root);
      await Bun.write(`${agents}/merged/.env`, 'SECRET=late\n');

      await removeStale(root, judged);
      expect(await Bun.file(`${quarantine}/merged/.env`).text()).toBe('SECRET=late\n');
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  it('judges again before moving: staged or committed work since then keeps it in place', async () => {
    const { root, git, agents, quarantine } = await repository('');
    try {
      await git('worktree', 'add', '--quiet', '-b', 'staged', `${agents}/staged`);
      await git('worktree', 'add', '--quiet', '-b', 'committed', `${agents}/committed`);
      const judged = await inspectWorktrees(root);
      expect(judged.map((j) => j.verdict.stale && j.verdict.removable)).toEqual([true, true]);

      // A version that exists only in the index, and a commit main does not have.
      await Bun.write(`${agents}/staged/draft.md`, 'staged, then gone from disk\n');
      await git('-C', `${agents}/staged`, 'add', 'draft.md');
      rmSync(`${agents}/staged/draft.md`);
      await git('-C', `${agents}/committed`, 'commit', '--quiet', '--allow-empty', '-m', 'late');

      const removals = await removeStale(root, judged);
      expect(removals.map((r) => [r.path, r.removed, r.failed]).sort()).toEqual([
        [`${agents}/committed`, false, false],
        [`${agents}/staged`, false, false],
      ]);
      expect(await git('-C', `${agents}/staged`, 'show', ':draft.md')).toBe(
        'staged, then gone from disk\n',
      );
      expect(existsSync(quarantine)).toBe(false);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  it('leaves a worktree that was locked after it was judged where it is', async () => {
    const { root, git, agents, quarantine } = await repository('');
    try {
      await git('worktree', 'add', '--quiet', '-b', 'merged', `${agents}/merged`);
      const judged = await inspectWorktrees(root);
      await git('worktree', 'lock', `${agents}/merged`);

      const removals = await removeStale(root, judged);
      expect(removals.map((r) => [r.removed, r.failed])).toEqual([[false, false]]);
      expect(removals[0]?.note).toContain('locked');
      expect(existsSync(`${agents}/merged`)).toBe(true);
      expect(existsSync(`${quarantine}/merged`)).toBe(false);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  it('sees an untracked file whatever status.showUntrackedFiles says', async () => {
    const { root, git, agents } = await repository('');
    try {
      await git('config', 'status.showUntrackedFiles', 'no');
      await git('worktree', 'add', '--quiet', '-b', 'merged', `${agents}/merged`);
      await Bun.write(`${agents}/merged/note.md`, 'not committed anywhere\n');

      const removals = await removeStale(root, await inspectWorktrees(root));
      expect(removals.map((r) => [r.removed, r.failed])).toEqual([[false, false]]);
      expect(existsSync(`${agents}/merged/note.md`)).toBe(true);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  it('a worktree whose status cannot be read is not clean: it is kept, with what git said', async () => {
    const { root, git, agents } = await repository('');
    try {
      await git('worktree', 'add', '--quiet', '-b', 'merged', `${agents}/merged`);
      // Deleted by hand, still registered: there is no directory to run status in.
      rmSync(`${agents}/merged`, { recursive: true });

      const removals = await removeStale(root, await inspectWorktrees(root));
      expect(removals.map((r) => [r.removed, r.failed])).toEqual([[false, false]]);
      expect(removals[0]?.note).toContain('git status failed');
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  it('refuses a quarantine directory that is a symlink out of the checkout', async () => {
    const { root, git, agents, quarantine } = await repository('.env\n');
    const shared = realpathSync(scratchDir('ulsp-shared-').dir);
    try {
      await git('worktree', 'add', '--quiet', '-b', 'merged', `${agents}/merged`);
      await Bun.write(`${agents}/merged/.env`, 'SECRET=1\n');
      mkdirSync(`${root}/.claude`, { recursive: true });
      symlinkSync(shared, quarantine);

      const removals = await removeStale(root, await inspectWorktrees(root));
      expect(removals.map((r) => [r.removed, r.failed])).toEqual([[false, true]]);
      expect(removals[0]?.note).toContain(`resolves to ${shared}`);
      expect(existsSync(`${agents}/merged/.env`)).toBe(true);
      expect(existsSync(`${shared}/merged`)).toBe(false);
    } finally {
      rmSync(root, { recursive: true, force: true });
      rmSync(shared, { recursive: true, force: true });
    }
  });

  it('refuses to overwrite an earlier quarantine of the same name', async () => {
    const { root, git, agents, quarantine } = await repository('');
    try {
      await git('worktree', 'add', '--quiet', '-b', 'merged', `${agents}/merged`);
      await Bun.write(`${quarantine}/merged/earlier.txt`, 'kept\n');

      const removals = await removeStale(root, await inspectWorktrees(root));
      expect(removals.map((r) => [r.removed, r.failed])).toEqual([[false, true]]);
      expect(removals[0]?.note).toContain(`${quarantine}/merged already exists`);
      expect(existsSync(`${agents}/merged`)).toBe(true);
      expect(existsSync(`${quarantine}/merged/earlier.txt`)).toBe(true);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });
});
