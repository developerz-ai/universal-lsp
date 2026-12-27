#!/usr/bin/env bun
/**
 * Print what a change affects, as JSON. Under Actions (CI's `detect` job) also decide which
 * lanes the run needs (scripts/lib/ci-plan.ts) and write them as the job's outputs. The local
 * `--changed` tier calls the SAME computeAffected(), so the two cannot drift.
 */
import { appendFileSync } from 'node:fs';

import { computeAffected } from './lib/affected.ts';
import { type CiEvent, planCi, tidyMost } from './lib/ci-plan.ts';
import { cli } from './lib/cli.ts';
import { run } from './lib/cmd.ts';
import { type DonorRun, donorRuns } from './lib/donor-runs.ts';
import { changedFiles, filesBetween, mergedTree } from './lib/git.ts';
import { type Judged, judgedTree } from './lib/judged-tree.ts';
import { portableChange, portableSince } from './lib/portable-change.ts';
import { releaseOnly } from './lib/release-only.ts';
import { type Proof, provenBy } from './lib/verified-tree.ts';

cli({
  usage: 'bun run scripts/changed.ts',
  about: 'Print the subsystems the change affects, against $BASE_REF (default origin/main).',
});

const baseRef = process.env.BASE_REF || 'origin/main';
const files = await changedFiles(baseRef);
console.log(JSON.stringify({ ...computeAffected(files), changedFiles: files.length }, null, 2));

const { GITHUB_OUTPUT, GITHUB_EVENT_NAME, GITHUB_SHA, GITHUB_REPOSITORY } = process.env;
if (GITHUB_OUTPUT) {
  const event = GITHUB_EVENT_NAME as CiEvent;
  const tree = (await run(['git', 'rev-parse', 'HEAD^{tree}'])).stdout.trim();
  // A run by hand has no base and runs everything, except on a release PR's branch: what that
  // adds to main is asked of its content.
  const bump = await releaseOnly(event === 'workflow_dispatch' ? 'origin/main' : baseRef);
  // What a pull request's run was tested over: the merge commit's first parent. Its proof is
  // named after it, and a push believes only the proof over its own `before` (verified-tree.ts).
  const base =
    event === 'pull_request' ? (await run(['git', 'rev-parse', 'HEAD^1'])).stdout.trim() : '';
  const proof = event === 'push' ? await proven(tree, baseRef) : undefined;
  const earlier = await donors(event);
  const judged = event === 'pull_request' ? await judgedBy(base, earlier) : undefined;
  const changed = judged?.since ?? files;
  const facts = {
    event,
    changed,
    portable: await (judged === undefined
      ? portableChange(baseRef, changed)
      : portableSince(judged.tree, changed)),
    releaseOnly: bump,
    proven: proof !== undefined,
  };
  // How much there is to compile is known after the clang-tidy plan, which needs this one's
  // scope: both answers go out, and ci.yml takes the one `tidy.ts --plan` names.
  const plan = planCi({ ...facts, reach: 'wide' });
  const narrow = planCi({ ...facts, reach: 'narrow' });
  if (bump) console.log('only the version bump release-please writes: the guards alone run');
  if (proof)
    console.log(`tree ${tree} was green in run ${proof.run} of #${proof.pull}: not run again`);
  if (judged)
    console.log(
      `run ${judged.run} was green over the same base: planned for the ${changed.length} file(s) since`,
    );
  console.log(JSON.stringify({ ...plan, narrow }, null, 2));
  // APPEND: $GITHUB_OUTPUT accumulates across every step in the job; writing truncates the
  // ones before.
  appendFileSync(
    GITHUB_OUTPUT,
    `${[
      `tree=${tree}`,
      `base=${base}`,
      `build_needed=${plan.build}`,
      `dev=${JSON.stringify(plan.dev)}`,
      `dev_narrow=${JSON.stringify(narrow.dev)}`,
      `asan=${JSON.stringify(plan.asan)}`,
      `asan_narrow=${JSON.stringify(narrow.asan)}`,
      `portability=${JSON.stringify(plan.portability)}`,
      `portability_narrow=${JSON.stringify(narrow.portability)}`,
      `tidy_scope=${plan.tidy ?? ''}`,
      `tidy_most=${tidyMost(plan)}`,
      `tidy_most_narrow=${tidyMost(narrow)}`,
      `donor_runs=${JSON.stringify(earlier.map(({ id }) => id))}`,
      `fill=${JSON.stringify(plan.fill)}`,
      `fill_narrow=${JSON.stringify(narrow.fill)}`,
      `share=${plan.share}`,
      `share_narrow=${narrow.share}`,
    ].join('\n')}\n`,
  );
}

/** GitHub's REST API, through the `gh` the runner has. */
async function api(path: string): Promise<unknown> {
  const answer = await run(['gh', 'api', path]);
  if (answer.code !== 0) throw new Error(`gh api ${path}: ${answer.stderr.trim()}`);
  return JSON.parse(answer.stdout);
}

/** GitHub's GraphQL API, the same way; `gh` fails on an answer that holds errors. */
async function graph(query: string, variables: Record<string, string>): Promise<unknown> {
  const fields = Object.entries({ query, ...variables }).flatMap(([k, v]) => ['-f', `${k}=${v}`]);
  const answer = await run(['gh', 'api', 'graphql', ...fields]);
  if (answer.code !== 0) throw new Error(`gh api graphql: ${answer.stderr.trim()}`);
  return JSON.parse(answer.stdout);
}

/** The run that proved this tree over `before`. An error is no proof: it costs a full run. */
async function proven(tree: string, before: string): Promise<Proof | undefined> {
  try {
    return await provenBy(api, graph, GITHUB_REPOSITORY ?? '', GITHUB_SHA ?? '', tree, before);
  } catch (error) {
    console.log(`::warning::cannot ask whether this tree is proven, so every lane runs: ${error}`);
    return undefined;
  }
}

/** The tree an earlier push proved over `base`. An error is none: it costs a full run. */
async function judgedBy(base: string, earlier: DonorRun[]): Promise<Judged | undefined> {
  try {
    const merged = (sha: string) => mergedTree(base, sha);
    const since = (tree: string) => filesBetween(tree, 'HEAD');
    return await judgedTree(api, GITHUB_REPOSITORY ?? '', base, earlier, merged, since);
  } catch (error) {
    console.log(`::warning::cannot ask what an earlier push proved, so all is planned: ${error}`);
    return undefined;
  }
}

/** This pull request's earlier runs. An error is none: the lanes compile what they miss. */
async function donors(event: CiEvent): Promise<DonorRun[]> {
  if (event !== 'pull_request') return [];
  try {
    const { pull_request: pull } = (await Bun.file(process.env.GITHUB_EVENT_PATH ?? '').json()) as {
      pull_request: {
        number: number;
        head: { ref: string; repo: { id: number } | null };
        base: { ref: string; repo: { id: number; default_branch: string } };
      };
    };
    // A fork's run starts from main's caches alone.
    if (pull.head.repo?.id !== pull.base.repo.id) return [];
    return await donorRuns(api, graph, GITHUB_REPOSITORY ?? '', {
      number: pull.number,
      base: pull.base.ref,
      protectedBase: pull.base.ref === pull.base.repo.default_branch,
      branch: pull.head.ref,
      repository: pull.head.repo.id,
      run: Number(process.env.GITHUB_RUN_ID),
      // The checkout is the merge commit: its second parent is the pull request's head. A commit
      // that was pushed over is not in the checkout, and git's refusal is a no.
      holds: async (sha) =>
        (await run(['git', 'merge-base', '--is-ancestor', sha, 'HEAD^2'])).code === 0,
    });
  } catch (error) {
    console.log(`::warning::cannot list this pull request's earlier runs: ${error}`);
    return [];
  }
}
