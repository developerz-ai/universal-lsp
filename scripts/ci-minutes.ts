#!/usr/bin/env bun
/**
 * Where the Actions minutes went (plan 101 slice 24, gold-standards cheap-CI
 * checklist): every job that COMPLETED in the report's window — every attempt
 * of a re-run included — rounded up to the minute per job as GitHub bills it,
 * summed per workflow + job. The daily `ci-minutes.yml` writes the table into
 * its job summary; nothing gates on it — it is the number to look at before
 * adding a lane.
 *
 * The window is whole UTC days ending at today 00:00Z, so consecutive daily
 * reports tile the timeline whatever minute the cron fires: a job lands in
 * exactly one. Runs are discovered by activity, not creation: a run created
 * days ago and re-run today has jobs in the window, so the listing reaches back
 * DISCOVERY_MS and keeps every run updated inside the window; a run older than
 * that is named as uncounted whenever the listing had more to show.
 *
 * Every API request — listing pages and job pages alike — spends one unit of a
 * budget well inside GITHUB_TOKEN's 1000 requests/hour. When it runs out the
 * report says how much it read; it never aborts and never passes a partial
 * total off as whole.
 *
 *   bun run scripts/ci-minutes.ts [--days 1]      needs gh, authenticated
 */
import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail } from './lib/log.ts';
import { REPO } from './repo-settings.ts';

const DAY_MS = 86_400_000;
/** How far back a run may have been created and still be re-run inside the window. */
const DISCOVERY_MS = 7 * DAY_MS;
/** API requests per report, listing and job pages together. */
export const REQUEST_BUDGET = 800;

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

export interface Window {
  start: number;
  end: number;
}

/** The `days` whole UTC days before today: [today 00:00Z - days, today 00:00Z). */
export function utcDayWindow(now: number, days: number): Window {
  const end = Math.floor(now / DAY_MS) * DAY_MS;
  return { start: end - days * DAY_MS, end };
}

/** Billed minutes per workflow + job, most expensive first; only jobs completed in `window`. */
export function billedMinutes(jobs: RunJob[], window?: Window): MinutesRow[] {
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

export function minutesTable(rows: MinutesRow[], window: Window): string {
  const total = rows.reduce((s, r) => s + r.minutes, 0);
  const day = (t: number) => new Date(t).toISOString().slice(0, 10);
  const span =
    window.end - window.start === DAY_MS
      ? `on ${day(window.start)} (UTC)`
      : `from ${day(window.start)} to ${day(window.end - 1)} (UTC)`;
  return [
    `**${total} billed minutes ${span}** (each job rounded up to a minute)`,
    '',
    '| workflow | job | runs | minutes |',
    '| --- | --- | --- | --- |',
    ...rows.map((r) => `| ${r.workflow} | ${r.job} | ${r.runs} | ${r.minutes} |`),
  ].join('\n');
}

/** Empty when every active run's jobs were read; otherwise the line that says the total is partial. */
export function coverageNote(read: number, active: number): string {
  if (read >= active) return '';
  return (
    `**partial**: jobs of ${read} of ${active} runs active in the window; the request ` +
    'budget caps one report, so run it more often or with fewer --days'
  );
}

/** Every attempt's jobs: without `filter=all` the endpoint returns the latest attempt only. */
export const jobsPath = (runId: number, page: number) =>
  `repos/${REPO}/actions/runs/${runId}/jobs?filter=all&per_page=100&page=${page}`;

/**
 * The listing is bounded above by the window's end (`created<=`), a past
 * instant: no run created while the report runs can shift a page and land a
 * run on two pages. Runs created after the end have no job completed inside.
 */
export const runsPath = (page: number, end: number) =>
  `repos/${REPO}/actions/runs?per_page=100&page=${page}&created=${encodeURIComponent(`<=${new Date(end).toISOString().replace(/\.\d+Z$/, 'Z')}`)}`;

/** The most runs GitHub returns for one filtered run listing, whatever the paging. */
const LISTING_CAP = 1000;

/** Job pages in flight at once: the old collector's parallelism, now under the budget. */
const IN_FLIGHT = 8;

type ListedRun = { id: number; name: string; created_at: string; updated_at: string };

/**
 * The jobs of every run active in `window`, within `budget` requests. `fetch`
 * answers one API path (one request); the listing comes newest-created first.
 * Every request is reserved against the budget before it is sent.
 */
export async function collect(
  fetch: (path: string) => Promise<unknown>,
  window: Window,
  budget: number,
): Promise<{ jobs: RunJob[]; note: string }> {
  let spent = 0;
  const reserve = () => {
    if (spent >= budget) return false;
    spent++;
    return true;
  };
  const cutoff = window.start - DISCOVERY_MS;
  const seen = new Set<number>();
  const active: ListedRun[] = [];
  let listingDone = false;
  let lookbackLimited = false;
  let listingCapped = false;
  let totalCount = 0;
  for (let page = 1; reserve(); page++) {
    const listing = (await fetch(runsPath(page, window.end))) as {
      total_count?: number;
      workflow_runs: ListedRun[];
    };
    totalCount = Math.max(totalCount, listing.total_count ?? 0);
    for (const r of listing.workflow_runs) {
      if (seen.has(r.id)) continue;
      seen.add(r.id);
      if (Date.parse(r.updated_at) >= window.start && Date.parse(r.created_at) < window.end)
        active.push(r);
    }
    const oldest = listing.workflow_runs.at(-1);
    if (listing.workflow_runs.length < 100 || !oldest) {
      listingDone = true;
      // GitHub serves at most LISTING_CAP runs of a filtered listing: an empty
      // page there is the cap, not the end, when more runs match.
      listingCapped = seen.size >= LISTING_CAP || totalCount > seen.size;
      break;
    }
    if (Date.parse(oldest.created_at) < cutoff) {
      // Stopped by the lookback with more runs behind: an older run re-run in
      // the window is not seen. Said in the report, never passed off as whole.
      listingDone = true;
      lookbackLimited = true;
      break;
    }
  }

  const perRun = new Map<number, RunJob[]>();
  let next = 0;
  const worker = async () => {
    while (next < active.length) {
      const r = active[next++] as ListedRun;
      const runJobs: RunJob[] = [];
      for (let page = 1; ; page++) {
        if (!reserve()) return; // budget gone: this run stays unread
        const res = (await fetch(jobsPath(r.id, page))) as {
          total_count: number;
          jobs: Array<Omit<RunJob, 'workflow'>>;
        };
        runJobs.push(...res.jobs.map((j) => ({ ...j, workflow: r.name })));
        if (runJobs.length >= res.total_count || res.jobs.length === 0) break;
      }
      perRun.set(r.id, runJobs);
    }
  };
  await Promise.all(Array.from({ length: Math.min(IN_FLIGHT, active.length) }, worker));
  const jobs = [...perRun.values()].flat();

  const notes = [coverageNote(perRun.size, active.length)];
  if (!listingDone) notes.push('**partial**: the run listing stopped at the request budget');
  if (listingCapped)
    notes.push(
      `**partial**: GitHub lists at most 1,000 runs of a filtered query; ${totalCount} matched, ` +
        `${seen.size} were read, so older runs re-run in the window may be missing`,
    );
  if (lookbackLimited)
    notes.push(
      `**partial**: runs created before ${new Date(cutoff).toISOString().slice(0, 10)} and ` +
        're-run in the window are not counted (the listing looks back 7 days)',
    );
  return { jobs, note: notes.filter(Boolean).join('\n') };
}

export class CiMinutesError extends Error {}

async function gh(path: string): Promise<unknown> {
  const res = await run(['gh', 'api', path], REPO_ROOT);
  if (res.code !== 0) throw new CiMinutesError(`gh api ${path} failed: ${res.stderr.trim()}`);
  return JSON.parse(res.stdout) as unknown;
}

if (import.meta.main) {
  const at = process.argv.indexOf('--days');
  const days = at > 0 ? Number(process.argv[at + 1]) : 1;
  if (!Number.isInteger(days) || days < 1) {
    fail(`--days wants a whole number of days, got ${process.argv[at + 1]}`);
    process.exit(2);
  }
  const window = utcDayWindow(Date.now(), days);
  const { jobs, note } = await collect(gh, window, REQUEST_BUDGET);
  console.log(minutesTable(billedMinutes(jobs, window), window));
  if (note) console.log(`\n${note}`);
}
