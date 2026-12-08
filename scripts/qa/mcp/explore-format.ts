/**
 * dz's parser for `explore` answers, copied as DATA so QA fails the moment our text
 * stops matching what the consumer actually parses (dz contract #2, ADR 0012).
 *
 * Source: ../developerz.ai/packages/review/src/related-context.ts:373-460
 * (commit 0342122a500d, 2026-12-07). When dz changes those regexes, re-copy them here
 * in the same PR as the matching engine change — never loosen them on our side.
 */

/** The header line above a fenced source block: ``**`path`** — …``. */
export const BLOCK_HEADER_RE = /^\*\*`([^`]+)`\*\*/;
/** A blast-radius line: ``- `name` (path:line) — …``. */
export const DEFINITION_RE = /^- `([^`]+)` \(([^\s():]+):(\d+)\)/;
/** The caller tail of a blast-radius line, up to the `;` that opens the tests segment. */
export const CALLERS_TAIL_RE = /—\s*\d+\s+callers?\s+in\s+([^;]+)/;
/** One backticked path inside a caller tail. */
export const BACKTICKED_PATH_RE = /`([^`]+)`/g;
/** A numbered source line inside a fence: `NNN<TAB>text`. */
export const NUMBERED_RE = /^(\d+)\t(.*)$/;
/** The hole between two runs. */
export const GAP_RE = /^\.\.\. \(gap\) \.\.\.\s*$/;

export interface ExploreShape {
  definitions: number;
  callerPaths: number;
  blocks: number;
  numberedLines: number;
  /** Lines inside a fence that are neither numbered nor a gap marker. */
  strayFenceLines: number;
}

/** dz's parseExplore, reduced to counts: what dz would extract from `text`. */
export function exploreShape(text: string): ExploreShape {
  const lines = text.split('\n');
  const shape: ExploreShape = {
    definitions: 0,
    callerPaths: 0,
    blocks: 0,
    numberedLines: 0,
    strayFenceLines: 0,
  };
  let i = 0;
  while (i < lines.length) {
    const line = lines[i] ?? '';
    if (DEFINITION_RE.test(line)) {
      shape.definitions++;
      const tail = CALLERS_TAIL_RE.exec(line);
      if (tail?.[1]) shape.callerPaths += [...tail[1].matchAll(BACKTICKED_PATH_RE)].length;
      i++;
      continue;
    }
    if (!BLOCK_HEADER_RE.test(line)) {
      i++;
      continue;
    }
    let j = i + 1;
    while (j < lines.length && (lines[j] ?? '').trim() === '') j++;
    if (!(lines[j] ?? '').startsWith('```')) {
      i = j;
      continue;
    }
    let numbered = 0;
    j++;
    while (j < lines.length && lines[j] !== '```') {
      const src = lines[j] ?? '';
      if (NUMBERED_RE.test(src)) numbered++;
      else if (!GAP_RE.test(src)) shape.strayFenceLines++;
      j++;
    }
    if (numbered > 0) shape.blocks++;
    shape.numberedLines += numbered;
    i = j + 1;
  }
  return shape;
}

/** What makes an explore answer usable by dz: at least one definition and one source block. */
export function exploreProblems(text: string): string[] {
  const s = exploreShape(text);
  const out: string[] = [];
  if (s.definitions === 0) out.push('no blast-radius line matches DEFINITION_RE');
  if (s.blocks === 0) out.push('no **`path`** header followed by a numbered fence');
  if (s.strayFenceLines > 0)
    out.push(`${s.strayFenceLines} fence lines are not NNN<TAB>text or a gap`);
  return out;
}
