import { describe, expect, it } from 'bun:test';

import type { Graph } from './branch-base.ts';
import { type Api, provenBy } from './verified-tree.ts';

const COMMIT = 'c'.repeat(40);
const TREE = '7'.repeat(40);
const HEAD = 'a'.repeat(40);
/** Main before the merge: the base the pull request's run was tested on. */
const BASE = 'e'.repeat(40);

/** What GitHub answers after a squash merge of PR 7, whose last run was green. */
function answers() {
  return {
    pull: {
      number: 7,
      merged_at: '2026-12-16T17:33:50Z' as string | null,
      merge_commit_sha: COMMIT as string | null,
      base: { ref: 'main', repo: { id: 1 } },
      head: { sha: HEAD, ref: 'feat/x', repo: { id: 1 } as { id: number } | null },
    },
    artifact: {
      name: `verified-tree-${TREE}-${BASE}`,
      expired: false,
      workflow_run: { id: 99, head_sha: HEAD, head_repository_id: 1 },
    },
    run: {
      path: '.github/workflows/ci.yml',
      event: 'pull_request',
      head_branch: 'feat/x',
      status: 'completed',
      conclusion: 'success' as string | null,
    },
    /** The bases of every pull request there was from its branch. */
    bases: ['main'],
  };
}
const apiOf =
  ({ pull, artifact, run }: ReturnType<typeof answers>): Api =>
  async (path) => {
    if (path === `repos/o/r/commits/${COMMIT}/pulls`) return [pull];
    if (path.startsWith('repos/o/r/actions/artifacts?name=verified-tree-'))
      return { artifacts: [artifact] };
    if (path === 'repos/o/r/actions/runs/99') return run;
    throw new Error(`unexpected request ${path}`);
  };

const graphOf =
  ({ bases }: ReturnType<typeof answers>): Graph =>
  async () => {
    const nodes = bases.map((baseRefName, i) => ({
      number: 7 + i,
      baseRefName,
      headRepository: { databaseId: 1 },
      timelineItems: { filteredCount: 0 },
    }));
    return { data: { repository: { pullRequests: { totalCount: nodes.length, nodes } } } };
  };

describe('a tree its pull request already proved', () => {
  it('is proven by the green run of the merged pull request, and names both', async () => {
    expect(await provenBy(apiOf(answers()), graphOf(answers()), 'o/r', COMMIT, TREE, BASE)).toEqual(
      {
        pull: 7,
        run: 99,
      },
    );
  });

  const unproven = (what: string, change: (a: ReturnType<typeof answers>) => void) =>
    it(`is not proven by ${what}`, async () => {
      const given = answers();
      change(given);
      expect(
        await provenBy(apiOf(given), graphOf(given), 'o/r', COMMIT, TREE, BASE),
      ).toBeUndefined();
    });
  unproven('a red run', (a) => {
    a.run.conclusion = 'failure';
  });
  unproven('a run that is still going', (a) => {
    a.run.status = 'in_progress';
    a.run.conclusion = null;
  });
  unproven('another workflow', (a) => {
    a.run.path = '.github/workflows/forged.yml';
  });
  unproven('a run started by hand', (a) => {
    a.run.event = 'workflow_dispatch';
  });
  unproven("an artifact of another branch's run", (a) => {
    a.artifact.workflow_run.head_sha = 'b'.repeat(40);
  });
  unproven("an artifact of a fork's run", (a) => {
    a.artifact.workflow_run.head_repository_id = 2;
  });
  unproven('an expired artifact', (a) => {
    a.artifact.expired = true;
  });
  unproven('an artifact of another tree', (a) => {
    a.artifact.name = `verified-tree-${'8'.repeat(40)}-${BASE}`;
  });
  // Another base is another diff: the run chose its lanes for changes this push may not have.
  unproven('a run of the same tree tested on another base', (a) => {
    a.artifact.name = `verified-tree-${TREE}-${'f'.repeat(40)}`;
  });
  unproven("another pull request's run at the same commit", (a) => {
    a.run.head_branch = 'feat/y';
  });
  // The same commit and branch, and a ci.yml that merged in whatever that base says of it.
  unproven('a run that may be of a second pull request, into another base', (a) => {
    a.bases.push('anybodys');
  });
  unproven('a pull request that was not merged as this commit', (a) => {
    a.pull.merge_commit_sha = 'd'.repeat(40);
  });
  unproven('a pull request that is still open', (a) => {
    a.pull.merged_at = null;
  });
  unproven('a pull request into another branch', (a) => {
    a.pull.base.ref = 'release';
  });
  unproven("a fork's pull request", (a) => {
    a.pull.head.repo = { id: 2 };
    a.artifact.workflow_run.head_repository_id = 2;
  });
  unproven('a pull request whose fork is gone', (a) => {
    a.pull.head.repo = null;
  });

  it('asks nothing for a ref or a tree that is no full hash', async () => {
    const never: Api = async (path) => {
      throw new Error(`asked ${path}`);
    };
    expect(await provenBy(never, graphOf(answers()), 'o/r', 'main', TREE, BASE)).toBeUndefined();
    expect(await provenBy(never, graphOf(answers()), 'o/r', COMMIT, '', BASE)).toBeUndefined();
    expect(
      await provenBy(never, graphOf(answers()), 'o/r', COMMIT, TREE, '0'.repeat(39)),
    ).toBeUndefined();
  });
});
