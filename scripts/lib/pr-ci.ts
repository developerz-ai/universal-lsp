/**
 * The failed CI jobs of a pull request's head, each with a short digest of its log
 * (scripts/lib/ci-digest.ts): what failed, without reading 12 000 lines.
 */
import { mkdirSync, readdirSync, writeFileSync } from 'node:fs';
import { join, relative } from 'node:path';

import { cleanLog, digest } from './ci-digest.ts';
import { shellWord } from './cmd.ts';
import { type Deps, GhError, PrError, type Repo, read } from './gh.ts';
import { REPO_ROOT } from './git.ts';

export interface Run {
  id: number;
  name: string;
  status: string;
  conclusion: string | null;
  html_url: string;
}

export interface Job {
  id: number;
  name: string;
  status: string;
  conclusion: string | null;
  html_url: string;
}

const FAILED = new Set(['failure', 'timed_out', 'startup_failure']);
const failed = (item: { conclusion: string | null }) => FAILED.has(item.conclusion ?? '');

/** Where a re-pin block lands: under tmp/, which git ignores. */
export const SAVE_DIR = join(REPO_ROOT, 'tmp', 'pr-ci');

async function headOf(deps: Deps, repo: Repo, pr: number): Promise<string> {
  const args = ['pr', 'view', String(pr), '--repo', repo.slug, '--json', 'headRefOid'];
  return (JSON.parse(await read(deps, args)) as { headRefOid: string }).headRefOid;
}

/** Every item of a REST listing, page after page of 100, until `total_count` are in. */
async function listed<T>(deps: Deps, path: string, key: string): Promise<T[]> {
  const items: T[] = [];
  for (let page = 1; ; page++) {
    const answer = JSON.parse(await read(deps, ['api', `${path}&page=${page}`])) as {
      total_count: number;
    } & Record<string, T[]>;
    const got = answer[key] ?? [];
    items.push(...got);
    if (items.length >= answer.total_count) return items;
    if (got.length === 0)
      throw new PrError(
        `${path}: page ${page} is empty at ${items.length} of ${answer.total_count} ${key}`,
      );
  }
}

export const runsOn = (deps: Deps, repo: Repo, sha: string) =>
  listed<Run>(
    deps,
    `repos/${repo.slug}/actions/runs?head_sha=${sha}&per_page=100`,
    'workflow_runs',
  );

export const jobsOf = (deps: Deps, repo: Repo, run: number) =>
  listed<Job>(
    deps,
    `repos/${repo.slug}/actions/runs/${run}/jobs?filter=latest&per_page=100`,
    'jobs',
  );

const jobLog = (deps: Deps, repo: Repo, run: Run, job: Job, whole: boolean) =>
  read(deps, [
    ...['run', 'view', String(run.id), '--repo', repo.slug, '--job', String(job.id)],
    whole ? '--log' : '--log-failed',
  ]);

export interface CiOptions {
  sha?: string;
  rerun: boolean;
  /** Print this job's whole cleaned log instead of the digests. */
  full?: string;
  saveDir?: string;
}

/** The baseline files a re-pin may replace: those in bench/baselines/, by repo path. */
export const baselines = () =>
  readdirSync(join(REPO_ROOT, 'bench', 'baselines'))
    .filter((name) => name.endsWith('.json'))
    .map((name) => `bench/baselines/${name}`);

const indent = (line: string) => `   ${line}`;

/** Print one failed job and its digest; save what the digest says to save. */
async function reportJob(deps: Deps, repo: Repo, run: Run, job: Job, saveDir: string) {
  deps.out(`✖ ${run.name} / ${job.name} — ${job.conclusion} — ${job.html_url}`);
  let log: string;
  try {
    log = await jobLog(deps, repo, run, job, false);
  } catch (error) {
    if (!(error instanceof GhError)) throw error;
    deps.out(indent(`(no log: ${error.message.replaceAll('\n', ' ')})`));
    return;
  }
  const found = digest(log);
  for (const line of found.lines) deps.out(indent(line));
  for (const block of found.saved) {
    mkdirSync(saveDir, { recursive: true });
    const path = join(saveDir, `${run.id}-${job.id}-${block.name}`);
    writeFileSync(path, block.content);
    const shown = relative(REPO_ROOT, path).startsWith('..') ? path : relative(REPO_ROOT, path);
    deps.out(indent(`re-pin block saved: ${shown}`));
    // The log names the target: a command only for one of the baselines in this checkout.
    const known = block.target !== undefined && baselines().includes(block.target);
    deps.out(
      indent(
        known
          ? `it replaces ${block.target}: cp ${shellWord(shown)} ${shellWord(block.target as string)}`
          : 'it names no file of bench/baselines/ as its baseline: compare it by hand',
      ),
    );
  }
}

async function printFull(deps: Deps, repo: Repo, runs: Array<[Run, Job[]]>, name: string) {
  const matches = runs.flatMap(([run, jobs]) =>
    jobs.filter((job) => job.name === name).map((job) => [run, job] as const),
  );
  const names = [...new Set(runs.flatMap(([, jobs]) => jobs.map((job) => job.name)))].sort();
  if (matches.length === 0)
    throw new PrError(`no job named '${name}' on this head. Jobs: ${names.join(', ')}`);
  if (matches.length > 1)
    throw new PrError(
      `'${name}' names a job in ${matches.length} runs: ${matches.map(([run]) => run.name).join(', ')}`,
    );
  const [run, job] = matches[0] as readonly [Run, Job];
  const log = await jobLog(deps, repo, run, job, true);
  for (const line of cleanLog(log)) deps.out(line);
}

/**
 * Every failed job of every workflow run on the head (or `sha`), each with its digest.
 * Returns how many runs failed; `rerun` re-runs the failed jobs of each completed one.
 */
export async function ciReport(
  deps: Deps,
  repo: Repo,
  pr: number,
  options: CiOptions,
): Promise<number> {
  const sha = options.sha ?? (await headOf(deps, repo, pr));
  const runs = await runsOn(deps, repo, sha);
  const withJobs: Array<[Run, Job[]]> = [];
  for (const run of runs) withJobs.push([run, await jobsOf(deps, repo, run.id)]);
  if (options.full !== undefined) {
    await printFull(deps, repo, withJobs, options.full);
    return 0;
  }
  const red = withJobs.filter(([run, jobs]) => failed(run) || jobs.some(failed));
  const running = runs.filter((run) => run.status !== 'completed').length;
  deps.out(
    `CI on ${sha}: ${runs.length} workflow run(s), ${red.length} failed, ${running} still running`,
  );
  for (const [run, jobs] of red) {
    const bad = jobs.filter(failed);
    if (bad.length === 0)
      deps.out(`✖ ${run.name} — ${run.conclusion} — ${run.html_url} (no job failed: the run did)`);
    for (const job of bad) await reportJob(deps, repo, run, job, options.saveDir ?? SAVE_DIR);
  }
  if (options.rerun)
    await rerun(
      deps,
      repo,
      red.map(([run]) => run),
    );
  return red.length;
}

async function rerun(deps: Deps, repo: Repo, runs: Run[]) {
  for (const run of runs) {
    if (run.status !== 'completed') {
      deps.out(
        `NOT RERUN ${run.name} (${run.id}): still ${run.status}; GitHub reruns a finished run only`,
      );
      continue;
    }
    await read(deps, ['run', 'rerun', String(run.id), '--repo', repo.slug, '--failed']);
    deps.out(`RERUN ${run.name} (${run.id}): its failed jobs are queued again`);
  }
}
