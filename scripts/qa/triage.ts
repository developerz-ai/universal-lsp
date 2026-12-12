/**
 * The codegraph differential's triage records (plan 101 slice 22, §Differential):
 * every ours-only / theirs-only item `bin/qa diff-codegraph` reports gets a
 * verdict — ours wrong, theirs wrong, or both acceptable — and a reason, in
 * `tests/qa/differential/<repo>.json`; items sharing a cause share a record. An "ours wrong" names its fix: the test
 * that pins it or the issue tracking it. The cutover (slice 26) waits on zero
 * "ours wrong" without one, so this check is what makes that gate mean anything.
 *
 * Pure: `scripts/qa/triage.test.ts` runs it over every checked-in file.
 */
import { realpathSync, statSync } from 'node:fs';
import { isAbsolute, relative, resolve, sep } from 'node:path';

export const TRIAGE_DIR = 'tests/qa/differential';

/** Verdict files (`<repo>.json`) without their raw report (`<repo>.diff.json`), and the reverse. */
export function unpaired(files: string[]): string[] {
  const names = new Set(files.filter((f) => f.endsWith('.json')));
  const out: string[] = [];
  for (const f of names) {
    const raw = f.endsWith('.diff.json');
    const partner = raw ? f.replace(/\.diff\.json$/, '.json') : f.replace(/\.json$/, '.diff.json');
    if (!names.has(partner))
      out.push(
        raw
          ? `${f} has no verdicts: triage it into ${partner}`
          : `${f} has no raw report ${partner}: check in the bin/qa diff-codegraph JSON it triages`,
      );
  }
  return out;
}

const IDENTITY = ['repo', 'commit', 'codegraph'] as const;
const VERDICTS = ['ours_wrong', 'theirs_wrong', 'both_acceptable'];
const SIDES = ['ours-only', 'theirs-only'];
const KINDS = ['callers', 'callees', 'impact', 'search'];
/** A test file by name (*.test.ts, *_test.cpp, *_test.c): what pins a fix. */
const TEST_PATH = /\.test\.ts$|_test\.(?:cpp|c)$/;
const ISSUE = /^https:\/\/github\.com\/[\w.-]+\/[\w.-]+\/issues\/\d+$/;

const text = (v: unknown): v is string => typeof v === 'string' && v.trim().length > 0;
const recordObject = (v: unknown): v is Record<string, unknown> =>
  typeof v === 'object' && v !== null && !Array.isArray(v);
const digest = (v: unknown): v is string => typeof v === 'string' && /^[0-9a-f]{64}$/.test(v);

export function isTriageTestFile(root: string, path: string): boolean {
  if (isAbsolute(path)) return false;
  try {
    const file = realpathSync(resolve(root, path));
    const rel = relative(realpathSync(root), file);
    return (
      rel !== '..' &&
      !rel.startsWith(`..${sep}`) &&
      !isAbsolute(rel) &&
      TEST_PATH.test(rel) &&
      statSync(file).isFile()
    );
  } catch {
    return false;
  }
}

/** Problems in one triage file, each naming the record and the fix; [] when complete. */
export function checkTriage(doc: unknown, exists: (repoPath: string) => boolean): string[] {
  const out: string[] = [];
  const d = (doc ?? {}) as Record<string, unknown>;
  for (const key of IDENTITY)
    if (!text(d[key]) && !(key === 'commit' && d[key] === null && digest(d.sourceSha256)))
      out.push(`header: "${key}" is missing — record what was compared`);
  if (!Array.isArray(d.records)) return [...out, '"records" must be an array'];
  d.records.forEach((r: unknown, i) => {
    if (!recordObject(r)) {
      out.push(`record ${i}: expected a verdict object`);
      return;
    }
    const items = Array.isArray(r.items) ? r.items : [];
    const at = `record ${i} (${String(r.kind)} ${String(r.symbol)})`;
    if (!KINDS.includes(r.kind as string)) out.push(`${at}: kind must be one of ${KINDS}`);
    if (!text(r.symbol)) out.push(`${at}: "symbol" is required`);
    if (items.length === 0 || !items.every(text))
      out.push(`${at}: "items" must list the differing path#name entries it triages`);
    if (!SIDES.includes(r.side as string)) out.push(`${at}: side must be one of ${SIDES}`);
    if (!VERDICTS.includes(r.verdict as string))
      out.push(`${at}: verdict must be one of ${VERDICTS}`);
    if (!text(r.reason)) out.push(`${at}: "reason" is empty — say why, in one sentence`);
    if (r.verdict === 'ours_wrong') {
      const fix = r.fix;
      if (!text(fix) || !(ISSUE.test(fix) || (TEST_PATH.test(fix) && exists(fix))))
        out.push(
          `${at}: "ours wrong" needs "fix": an existing test file (*.test.ts, *_test.cpp) or a GitHub issue URL ` +
            `(got ${JSON.stringify(fix)})`,
        );
    }
  });
  return out;
}

/**
 * A triage pattern: `**` matches anything (across `/`), `*` anything inside one
 * path segment, every other character itself. An exact `path#name` item is a
 * pattern with no wildcard.
 */
export function globMatch(pattern: string, value: string): boolean {
  const re = pattern
    .split('**')
    .map((part) =>
      part
        .split('*')
        .map((lit) => lit.replace(/[.+?^${}()|[\]\\]/g, '\\$&'))
        .join('[^/]*'),
    )
    .join('.*');
  return new RegExp(`^${re}$`).test(value);
}

interface RawRow {
  kind: string;
  symbol: string;
  oursOnly: string[];
  theirsOnly: string[];
}

/**
 * Every (kind, subject, side, item) the raw `bin/qa diff-codegraph` report lists
 * is covered by exactly one record: same kind and side, a `symbol` pattern
 * matching the subject, an `items` pattern matching the item. A partial triage
 * reads as "triaged" while most of the diff went unread.
 */
export function coverage(raw: unknown, triage: unknown): string[] {
  const report = (raw ?? {}) as Record<string, unknown>;
  const verdicts = (triage ?? {}) as Record<string, unknown>;
  const rows = report.triage as RawRow[];
  if (!Array.isArray(rows)) return ['raw report must provide a triage array'];
  const mismatches = IDENTITY.filter(
    (key) =>
      (!text(report[key]) &&
        !(key === 'commit' && report[key] === null && digest(report.sourceSha256))) ||
      report[key] !== verdicts[key],
  );
  if (
    (report.sourceSha256 !== undefined || verdicts.sourceSha256 !== undefined) &&
    (!digest(report.sourceSha256) || report.sourceSha256 !== verdicts.sourceSha256)
  )
    return ['comparison identity mismatch: sourceSha256'];
  if (mismatches.length) return mismatches.map((key) => `comparison identity mismatch: ${key}`);
  if (!Array.isArray(report.problems) || report.problems.length !== 0)
    return ['raw report must have an empty problems list before verdict coverage'];
  const strings = (items: unknown) => Array.isArray(items) && items.every(text);
  const malformed = rows.findIndex(
    (row) =>
      !row ||
      !KINDS.includes(row.kind) ||
      !text(row.symbol) ||
      !strings(row.oursOnly) ||
      !strings(row.theirsOnly),
  );
  if (malformed !== -1) return [`raw report row ${malformed} has invalid comparison fields`];
  if (!Array.isArray(verdicts.records)) return ['"records" must be an array'];
  const invalid = verdicts.records.findIndex((record: unknown) => !recordObject(record));
  if (invalid !== -1) return [`record ${invalid}: expected a verdict object`];
  const records = verdicts.records as Array<Record<string, unknown>>;
  const used = new Set<number>();
  const out: string[] = [];
  for (const row of rows) {
    for (const [side, items] of [
      ['ours-only', row.oursOnly],
      ['theirs-only', row.theirsOnly],
    ] as const) {
      for (const item of items) {
        const hits = records.flatMap((r, i) =>
          r.kind === row.kind &&
          r.side === side &&
          typeof r.symbol === 'string' &&
          globMatch(r.symbol, row.symbol) &&
          Array.isArray(r.items) &&
          r.items.some((p) => typeof p === 'string' && globMatch(p, item))
            ? [i]
            : [],
        );
        for (const i of hits) used.add(i);
        const at = `${row.kind} ${side} ${item} (subject ${row.symbol})`;
        if (hits.length === 0) out.push(`${at}: no record covers it — triage it`);
        else if (hits.length > 1)
          out.push(
            `${at}: covered by ${hits.length} records (${hits.join(', ')}) — one verdict each`,
          );
      }
    }
  }
  records.forEach((r, i) => {
    if (!used.has(i))
      out.push(
        `record ${i} (${String(r.kind)} ${String(r.symbol)}): covers nothing in the raw report — stale`,
      );
  });
  return out;
}
