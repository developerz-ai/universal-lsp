import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { REPO_ROOT } from './lib/git.ts';

/**
 * GitHub holds a pull_request run of a PR GITHUB_TOKEN opened as `action_required`, with no
 * jobs, until someone approves it; a dispatched run never joins the PR's checks. So the
 * release PR's required checks only ever come from its held runs: release-please.yml's
 * `approve` job approves them, and only them.
 */
interface Step {
  name?: string;
  uses?: string;
  run?: string;
}
interface Job {
  needs?: string | string[];
  permissions?: Record<string, string>;
  steps: Step[];
}
const workflow = Bun.YAML.parse(
  await Bun.file(`${REPO_ROOT}/.github/workflows/release-please.yml`).text(),
) as { jobs: Record<string, Job> };
const { approve: job, dispatch } = workflow.jobs;
const step = job?.steps.find((s) => s.name === "Approve each release PR's held runs");

// Runs the workflow's own shell, several times a test: past 5 s on a loaded machine.
setDefaultTimeout(60_000);

const REPO_ID = 1;
const BRANCH = 'release-please--branches--main';
const CI = '.github/workflows/ci.yml';
const TITLE = '.github/workflows/pr-title.yml';

interface Run {
  id: number;
  path: string;
  conclusion: string | null;
  head_branch?: string;
  head_repository?: { id: number };
  pull_requests?: { number: number }[];
}
const held = (id: number, path: string, from: Partial<Run> = {}): Run => ({
  id,
  path,
  conclusion: 'action_required',
  ...from,
});
const started = (id: number, path: string): Run => ({ id, path, conclusion: null });

/**
 * Runs the step against a fake `gh`: pull request #7 from BRANCH of this repository, and
 * one listing of the runs at its head per poll, the last repeated. Returns the exit code,
 * stdout and every approval.
 */
async function approve(polls: Run[][], prs = [7]) {
  const dir = mkdtempSync(join(tmpdir(), 'ulsp-approve-'));
  const log = join(dir, 'gh.log');
  const count = join(dir, 'listed');
  const own = {
    head_branch: BRANCH,
    head_repository: { id: REPO_ID },
    // GitHub lists every open PR of the run's head; the fake has one listing for all of `prs`.
    pull_requests: prs.map((number) => ({ number })),
  };
  for (const [i, runs] of polls.entries())
    writeFileSync(
      join(dir, `runs${i}.json`),
      JSON.stringify({ workflow_runs: runs.map((r) => ({ ...own, ...r })) }),
    );
  const pull = {
    head: { sha: 'abc123', ref: BRANCH, repo: { id: REPO_ID } },
    base: { repo: { id: REPO_ID } },
  };
  writeFileSync(join(dir, 'pull.json'), JSON.stringify(pull));
  writeFileSync(
    join(dir, 'gh'),
    [
      '#!/bin/sh',
      `echo "$*" >> "${log}"`,
      `case "$*" in *-X\\ POST*) exit 0 ;; *pulls/*) cat "${dir}/pull.json" ;;`,
      `  *runs\\?*) n=$(cat "${count}" 2>/dev/null || echo 0); echo $((n + 1)) > "${count}"`,
      `    last=${polls.length - 1}; [ "$n" -gt "$last" ] && n=$last; cat "${dir}/runs$n.json" ;;`,
      'esac',
    ].join('\n'),
  );
  writeFileSync(join(dir, 'sleep'), '#!/bin/sh\n');
  for (const bin of ['gh', 'sleep']) chmodSync(join(dir, bin), 0o755);
  const proc = Bun.spawn(['bash', '-c', step?.run ?? 'exit 99'], {
    env: {
      PATH: `${dir}:${process.env.PATH}`,
      GH_REPO: 'o/r',
      PRS: JSON.stringify(prs.map((number) => ({ number, headBranchName: BRANCH }))),
    },
    stdout: 'pipe',
    stderr: 'ignore',
  });
  const [code, out] = await Promise.all([proc.exited, new Response(proc.stdout).text()]);
  let calls: string[] = [];
  try {
    calls = readFileSync(log, 'utf8').trim().split('\n');
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
  const approved = calls
    .filter((c) => c.startsWith('api -X POST'))
    .map((c) => Number(/runs\/(\d+)\/approve/.exec(c)?.[1]));
  return { code, out, approved };
}

describe("the release PR's held runs", () => {
  it('approves CI and the title check at the head', async () => {
    const { code, approved } = await approve([[held(1, CI), held(2, TITLE)]]);
    expect({ code, approved }).toEqual({ code: 0, approved: [1, 2] });
  });

  it('waits for each workflow on its own: CI listed first, the title check a poll later', async () => {
    const { code, approved } = await approve([[], [held(1, CI)], [held(1, CI), held(2, TITLE)]]);
    expect({ code, approved }).toEqual({ code: 0, approved: [1, 2] });
  });

  it('approves nothing that already started', async () => {
    const { code, approved } = await approve([[started(1, CI), started(2, TITLE)]]);
    expect({ code, approved }).toEqual({ code: 0, approved: [] });
  });

  it('names the workflow that never appeared, and still approves the one that did', async () => {
    const { code, out, approved } = await approve([[held(1, CI)]]);
    expect(code).not.toBe(0);
    expect(approved).toEqual([1]);
    expect(out).toContain('::error::release PR #7 has no pr-title.yml run');
    expect(out).toContain('close and reopen');
    expect(out).not.toContain('no ci.yml run');
  });

  it("approves only this PR's runs: not a fork's or another branch's at the same commit", async () => {
    const { code, approved } = await approve([
      [
        held(1, CI),
        held(2, TITLE),
        held(3, CI, { head_repository: { id: 99 } }),
        held(4, TITLE, { head_branch: 'other' }),
      ],
    ]);
    expect({ code, approved }).toEqual({ code: 0, approved: [1, 2] });
  });

  it("counts and approves only this PR's runs: not another PR's from the same branch and commit", async () => {
    const other = { pull_requests: [{ number: 9 }] };
    const { code, approved } = await approve([
      [held(3, CI, other), held(4, TITLE, other)],
      [held(3, CI, other), held(4, TITLE, other), held(1, CI), held(2, TITLE)],
    ]);
    expect({ code, approved }).toEqual({ code: 0, approved: [1, 2] });
  });

  it('approves only the expected workflows', async () => {
    const { approved } = await approve([
      [held(1, CI), held(2, TITLE), held(5, '.github/workflows/other.yml')],
    ]);
    expect(approved).toEqual([1, 2]);
  });

  it('goes on to the next release PR when one fails, then fails', async () => {
    const { code, approved } = await approve([[held(1, CI)]], [7, 8]);
    expect(code).not.toBe(0);
    expect(approved).toEqual([1, 1]);
  });
});

describe('the approve job', () => {
  it('is its own job, so a held PR never stops a tagged release from starting', () => {
    expect(job?.needs).toBe('release-please');
    expect(dispatch?.needs).toBe('release-please');
    expect(job?.permissions).toEqual({ actions: 'write', 'pull-requests': 'read' });
    expect(step?.uses).toBeUndefined();
    const dispatched = dispatch?.steps.map((s) => s.run ?? '').join('\n') ?? '';
    expect(dispatched).not.toContain('approve');
  });
});
