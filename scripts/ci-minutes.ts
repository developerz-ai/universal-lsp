#!/usr/bin/env bun
/**
 * Where the Actions minutes went (plan 101 slice 24, gold-standards cheap-CI
 * checklist): every job that COMPLETED in the last N days — every attempt of a
 * re-run included — rounded up to the minute per job as GitHub bills it,
 * summed per workflow + job. The daily `ci-minutes.yml` writes the table into
 * its job summary; nothing gates on it — it is the number to look at before
 * adding a lane.
 *
 * Windowed by job completion, so a run that straddles two reports lands in
 * exactly one: runs are listed from a day before the window (LOOKBACK_MS) and
 * only jobs completed inside it count. The API work is bounded (MAX_RUNS job
 * listings, under GITHUB_TOKEN's 1000 requests/hour); a capped report says so.
 *
 *   bun run scripts/ci-minutes.ts [--days 1]      needs gh, authenticated
 */
import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail } from './lib/log.ts';
import { runPool } from './lib/pool.ts';
import { REPO } from './repo-settings.ts';

const LOOKBACK_MS = 86_400_000;
/** Job listings per report: with the run-listing pages, well inside 1000 requests/hour. */
const MAX_RUNS = 600;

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

/** Billed minutes per workflow + job, most expensive first; only jobs completed in `window`. */
export function billedMinutes(
  jobs: RunJob[],
  window?: { start: number; end: number },
): MinutesRow[] {
  const rows = new Map<string, MinutesRow>();
  for (const j of jobs) {
    if (!j.started_at || !j.completed_at) continue;
    const done = Date.parse(j.completed_at);
    if (window && (done < window.start || done >= window.end)) continue;
    const ms = done - Date.parse(j.started_at);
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

/** Empty when every listed run was read; otherwise the line that says the total is partial. */
export function coverageNote(fetched: number, total: number): string {
  if (fetched >= total) return '';
  return (
    `**partial**: jobs of ${fetched} of ${total} runs; the API budget caps one report, ` +
    'so run it more often or with fewer --days'
  );
}

/** Every attempt's jobs: without `filter=all` the endpoint returns the latest attempt only. */
export const jobsPath = (runId: number) =>
  `repos/${REPO}/actions/runs/${runId}/jobs?filter=all&per_page=100`;

export class CiMinutesError extends Error {}

async function gh(args: string[]): Promise<unknown> {
  const res = await run(['gh', 'api', ...args], REPO_ROOT);
  if (res.code !== 0)
    throw new CiMinutesError(`gh api ${args.join(' ')} failed: ${res.stderr.trim()}`);
  return JSON.parse(res.stdout) as unknown;
}

if (import.meta.main) {
  const at = process.argv.indexOf('--days');
  const days = at > 0 ? Number(process.argv[at + 1]) : 1;
  if (!Number.isInteger(days) || days < 1) {
    fail(`--days wants a whole number of days, got ${process.argv[at + 1]}`);
    process.exit(2);
  }
  const end = Date.now();
  const window = { start: end - days * 86_400_000, end };
  const listedFrom = new Date(window.start - LOOKBACK_MS).toISOString().replace(/\.\d+Z$/, 'Z');
  type Run = { id: number; name: string };
  const runs: Run[] = [];
  let total = 0;
  for (let page = 1; runs.length < MAX_RUNS; page++) {
    const listing = (await gh([
      `repos/${REPO}/actions/runs?created=>=${listedFrom}&per_page=100&page=${page}`,
    ])) as { total_count: number; workflow_runs: Run[] };
    total = listing.total_count;
    runs.push(...listing.workflow_runs);
    if (listing.workflow_runs.length < 100) break;
  }
  const read = runs.slice(0, MAX_RUNS);
  const perRun = await runPool(read, 8, async (r) => {
    const pages = (await gh(['--paginate', '--slurp', jobsPath(r.id)])) as Array<{
      jobs: Array<Omit<RunJob, 'workflow'>>;
    }>;
    return pages.flatMap((p) => p.jobs).map((j) => ({ ...j, workflow: r.name }));
  });
  console.log(minutesTable(billedMinutes(perRun.flat(), window), days));
  const note = coverageNote(read.length, total);
  if (note) console.log(`\n${note}`);
}
