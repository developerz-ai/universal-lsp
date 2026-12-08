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
export const TRIAGE_DIR = 'tests/qa/differential';

const VERDICTS = ['ours_wrong', 'theirs_wrong', 'both_acceptable'];
const SIDES = ['ours-only', 'theirs-only'];
const KINDS = ['callers', 'callees', 'impact', 'search'];
const ISSUE = /^https:\/\/github\.com\/[\w.-]+\/[\w.-]+\/issues\/\d+$/;

const text = (v: unknown): v is string => typeof v === 'string' && v.trim().length > 0;

/** Problems in one triage file, each naming the record and the fix; [] when complete. */
export function checkTriage(doc: unknown, exists: (repoPath: string) => boolean): string[] {
  const out: string[] = [];
  const d = (doc ?? {}) as Record<string, unknown>;
  for (const key of ['repo', 'commit', 'codegraph'])
    if (!text(d[key])) out.push(`header: "${key}" is missing — record what was compared`);
  const records = Array.isArray(d.records) ? (d.records as Array<Record<string, unknown>>) : [];
  if (records.length === 0) out.push('no records: triage the diff before committing the file');
  records.forEach((r, i) => {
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
      if (!text(fix) || !(ISSUE.test(fix) || exists(fix)))
        out.push(
          `${at}: "ours wrong" needs "fix": an existing test path or a GitHub issue URL ` +
            `(got ${JSON.stringify(fix)})`,
        );
    }
  });
  return out;
}
