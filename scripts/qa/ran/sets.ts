/**
 * evals/ran/<set>.json: which test files of a pinned repository run which of its functions, as
 * seen by running them (scripts/qa/ran/record.ts). A test that runs a function is one its change can
 * break, so this is what `affected` and `impact` are held to.
 */
import { existsSync, readdirSync } from 'node:fs';
import { basename, join } from 'node:path';

import type { CorpusRepo } from '../corpus-manifest.ts';
import { REPO_ROOT } from '../lib/paths.ts';
import { QaError } from '../lib/stats.ts';

export const RAN = join(REPO_ROOT, 'evals/ran');

export interface RanMethod {
  /** `path:line`, the line its name is on. */
  at: string;
  name: string;
  /** Places in `files`, ascending. */
  ran: number[];
}

export interface RanSet {
  name: string;
  /** `<corpus name>@<first 12 of the pinned commit>`. */
  repo: string;
  /** How many functions were seen running; `methods` has some of them. */
  functions: number;
  /** Every test file that ran. */
  files: string[];
  methods: RanMethod[];
}

/** As the file has it: a function a line, `"path:line name": "0-12 15"`, so that a diff can be read. */
interface StoredSet extends Omit<RanSet, 'methods'> {
  methods: Record<string, string>;
}

/** `[0, 1, 2, 5]` as `0-2 5`. */
export function toRanges(numbers: number[]): string {
  const out: [number, number][] = [];
  for (const n of numbers) {
    const last = out.at(-1);
    if (last && last[1] === n - 1) last[1] = n;
    else out.push([n, n]);
  }
  return out.map(([a, b]) => (a === b ? `${a}` : `${a}-${b}`)).join(' ');
}

export function fromRanges(text: string): number[] {
  return text.split(' ').flatMap((range) => {
    const [, from, to = from] = /^(\d+)(?:-(\d+))?$/.exec(range) ?? [];
    const [a, b] = [Number(from), Number(to)];
    if (!(b >= a)) throw new QaError(`"${range}" is no range of test files`);
    return Array.from({ length: b - a + 1 }, (_, i) => a + i);
  });
}

export const stored = (s: RanSet): StoredSet => ({
  ...s,
  methods: Object.fromEntries(s.methods.map((m) => [`${m.at} ${m.name}`, toRanges(m.ran)])),
});

export const unstored = (s: StoredSet): RanSet => ({
  ...s,
  methods: Object.entries(s.methods).map(([key, ran]) => {
    const [at = '', name = ''] = key.split(' ');
    return { at, name, ran: fromRanges(ran) };
  }),
});

export const ranPath = (name: string) => join(RAN, `${name}.json`);

export function validateRanSet(s: RanSet, corpus: CorpusRepo[]): string[] {
  const at = `evals/ran/${s.name}.json`;
  const out: string[] = [];
  const [name, pin] = s.repo.split('@');
  const commit = corpus.find((r) => r.name === name)?.commit?.slice(0, 12);
  if (pin !== commit)
    out.push(`${at}: recorded on ${s.repo}, the corpus pins ${commit}: record it anew`);
  if (new Set(s.files).size !== s.files.length) out.push(`${at}: a test file is listed twice`);
  for (const m of s.methods)
    if (!m.ran.length || m.ran.some((i, k) => !s.files[i] || i <= (m.ran[k - 1] ?? -1)))
      out.push(`${at}: ${m.at} is run by no test file, or by one that is not listed`);
  return out;
}

export async function loadRanSets(names: string[], corpus: CorpusRepo[]): Promise<RanSet[]> {
  const known = readdirSync(RAN)
    .map((f) => basename(f, '.json'))
    .filter((f) => f !== 'baseline')
    .sort();
  const absent = names.filter((n) => !existsSync(ranPath(n)));
  if (absent.length)
    throw new QaError(`nothing is recorded of ${absent.join(', ')} (known: ${known.join(', ')})`);
  const sets = await Promise.all(
    (names.length ? names : known).map(async (n) => unstored(await Bun.file(ranPath(n)).json())),
  );
  const errors = sets.flatMap((s) => validateRanSet(s, corpus));
  if (errors.length) throw new QaError(errors.join('\n  '));
  return sets;
}

export async function writeRanSet(s: RanSet): Promise<void> {
  await Bun.write(ranPath(s.name), `${JSON.stringify(stored(s), null, 2)}\n`);
}
