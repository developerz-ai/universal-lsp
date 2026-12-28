/**
 * What an older ulsp finds in a project and this one does not, file by file. A total hides it: a
 * project can gain 10,000 symbols and lose every function of one header (`bin/qa big --against`).
 */
import { createReadStream } from 'node:fs';

export interface Found {
  kind: string;
  name: string;
  line: number;
}

/** The symbols of each file; one without any is there too. */
export type Symbols = Map<string, Found[]>;

/** JSON lines end at a newline alone. `readline` ends one at U+2028 too, which a name may hold. */
export async function* linesOf(file: string): AsyncGenerator<string> {
  let rest = '';
  for await (const chunk of createReadStream(file, 'utf8')) {
    const lines = (rest + chunk).split('\n');
    rest = lines.pop() ?? '';
    yield* lines;
  }
  if (rest !== '') yield rest;
}

/** Of `ulsp export --jsonl <file>`, which writes all nodes before the first edge. */
export async function symbolsOf(file: string): Promise<Symbols> {
  const out: Symbols = new Map();
  for await (const line of linesOf(file)) {
    const node = JSON.parse(line);
    if (node.type !== 'node') break;
    if (!node.path) continue;
    const found = out.get(node.path) ?? [];
    out.set(node.path, found);
    if (node.kind !== 'file') found.push({ kind: node.kind, name: node.name, line: node.line });
  }
  return out;
}

export interface LostFile {
  path: string;
  before: number;
  /** null: the file is not in the index any more. */
  now: number | null;
  /** Those with no symbol on their line now: one of another name there is a better reading. */
  gone: Found[];
}

/** The files with fewer symbols than before, the largest loss first. */
export function lost(before: Symbols, now: Symbols): LostFile[] {
  const out: LostFile[] = [];
  for (const [path, had] of before) {
    const has = now.get(path);
    if (has !== undefined && has.length >= had.length) continue;
    const lines = new Set(has?.map((s) => s.line));
    out.push({
      path,
      before: had.length,
      now: has?.length ?? null,
      gone: had.filter((s) => !lines.has(s.line)),
    });
  }
  return out.sort((a, b) => b.before - (b.now ?? 0) - (a.before - (a.now ?? 0)));
}

/** To be read by a person: each symbol that is gone, with the line it was on. */
export const lostText = (files: LostFile[]): string =>
  files
    .map((f) => {
      const gone = f.gone.map((s) => `  ${f.path}:${s.line} ${s.kind} ${s.name}\n`).join('');
      return `${f.path}: ${f.before} -> ${f.now ?? 'not indexed'}\n${gone}`;
    })
    .join('');
