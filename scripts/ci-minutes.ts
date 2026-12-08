#!/usr/bin/env bun
/**
 * Where the Actions minutes went (plan 101 slice 24, gold-standards cheap-CI
 * checklist): every job of every run in the last N days, rounded up to the
 * minute per job as GitHub bills it, summed per workflow + job. The daily
 * `ci-minutes.yml` writes the table into its job summary; nothing gates on it —
 * it is the number to look at before adding a lane.
 *
 *   bun run scripts/ci-minutes.ts [--days 1]      needs gh, authenticated
 */
import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail } from './lib/log.ts';
import { runPool } from './lib/pool.ts';
import { REPO } from './repo-settings.ts';

export interface RunJob {
  workflow: string;
  name: string;
  started_at: string | null;
  completed_at: string | null;
}

export interface MinutesRow {
  workflow: string;
  job: string;
  runs: number;
  minutes: number;
}

/** Billed minutes per workflow + job, most expensive first. */
export function billedMinutes(jobs: RunJob[]): MinutesRow[] {
  const rows = new Map<string, MinutesRow>();
  for (const j of jobs) {
    if (!j.started_at || !j.completed_at) continue;
    const ms = Date.parse(j.completed_at) - Date.parse(j.started_at);
    if (!(ms > 0)) continue;
    const key = `${j.workflow}\u0000${j.name}`;
    const row = rows.get(key) ?? { workflow: j.workflow, job: j.name, runs: 0, minutes: 0 };
    row.runs += 1;
    row.minutes += Math.ceil(ms / 60_000);
    rows.set(key, row);
  }
  return [...rows.values()].sort((a, b) => b.minutes - a.minutes);
}

export function minutesTable(rows: MinutesRow[], days: number): string {
  const total = rows.reduce((s, r) => s + r.minutes, 0);
  return [
    `**${total} billed minutes over the last ${days} days** (each job rounded up to a minute)`,
    '',
    '| workflow | job | runs | minutes |',
    '| --- | --- | --- | --- |',
    ...rows.map((r) => `| ${r.workflow} | ${r.job} | ${r.runs} | ${r.minutes} |`),
  ].join('\n');
}

export class CiMinutesError extends Error {}

async function gh(path: string): Promise<unknown[]> {
  const res = await run(['gh', 'api', '--paginate', '--slurp', path], REPO_ROOT);
  if (res.code !== 0) throw new CiMinutesError(`gh api ${path} failed: ${res.stderr.trim()}`);
  return JSON.parse(res.stdout) as unknown[];
}

if (import.meta.main) {
  const at = process.argv.indexOf('--days');
  const days = at > 0 ? Number(process.argv[at + 1]) : 1;
  if (!Number.isInteger(days) || days < 1) {
    fail(`--days wants a whole number of days, got ${process.argv[at + 1]}`);
    process.exit(2);
  }
  const since = new Date(Date.now() - days * 86_400_000).toISOString().replace(/\.\d+Z$/, 'Z');
  const pages = (await gh(
    `repos/${REPO}/actions/runs?created=>=${since}&status=completed&per_page=100`,
  )) as Array<{ workflow_runs: Array<{ id: number; name: string }> }>;
  // One request per run: a busy day is ~300 runs, inside GITHUB_TOKEN's 1000/hour.
  const perRun = await runPool(
    pages.flatMap((p) => p.workflow_runs),
    8,
    async (r) => {
      const jobPages = (await gh(`repos/${REPO}/actions/runs/${r.id}/jobs?per_page=100`)) as Array<{
        jobs: Array<Omit<RunJob, 'workflow'>>;
      }>;
      return jobPages.flatMap((p) => p.jobs).map((j) => ({ ...j, workflow: r.name }));
    },
  );
  const jobs: RunJob[] = perRun.flat();
  console.log(minutesTable(billedMinutes(jobs), days));
}
