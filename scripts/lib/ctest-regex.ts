/**
 * What ctest reads in a regex: CMake's own dialect, `^ $ . [ ] * + ? | ( )` and a backslash that
 * makes the next character plain (kwsys RegularExpression.cxx, the same for `string(REGEX)`).
 * `\d` is the letter d there, `x{2}` is an x and three signs, and a regex that it cannot compile
 * selects nothing. Neither is an error of ctest's: it lists no test, after a build of everything.
 */

/** For the letters that are a class elsewhere, what says the same here. */
const CLASSES: Record<string, string> = {
  d: '[0-9]',
  D: '[^0-9]',
  w: '[A-Za-z0-9_]',
  W: '[^A-Za-z0-9_]',
  s: '[ ]',
  S: '[^ ]',
  b: '(^|[./_]) and (\\.|$)',
};

interface Fault {
  /** The part of the regex that is meant. */
  part: string;
  /** What ctest makes of it. */
  reads: string;
  fix: string;
}

function faultOf(regex: string): Fault | undefined {
  /** Nothing stands here yet that a `*` could repeat. */
  let nothing = true;
  let open = 0;
  for (let i = 0; i < regex.length; i++) {
    const c = regex[i] as string;
    const next = regex[i + 1];
    if (c === '\\') {
      if (next === undefined)
        return { part: c, reads: 'an escape of nothing', fix: 'write \\\\ for a backslash' };
      if (/\w/.test(next))
        return {
          part: c + next,
          reads: `the plain character '${next}'`,
          fix: `write ${CLASSES[next] ?? next}`,
        };
      i++;
    } else if (c === '[') {
      const from = i + (next === '^' ? 2 : 1);
      // A `]` that comes first is one of the characters.
      const to = regex.indexOf(']', from + 1);
      const set = regex.slice(i, to + 1);
      if (to < 0)
        return { part: regex.slice(i), reads: 'a set that nothing ends', fix: 'close it with ]' };
      const named = /\[[:.=]\w+[:.=]$/.exec(set.slice(0, -1))?.[0];
      if (named !== undefined)
        return { part: `${named}]`, reads: 'its characters', fix: 'write them out, as [A-Za-z]' };
      if (set.includes('\\'))
        return { part: set, reads: 'a backslash too', fix: 'write the character without one' };
      i = to;
    } else if (c === '(') {
      open++;
      if (next === '?') {
        const plain = regex[i + 2] === ':';
        return {
          part: regex.slice(i, i + (/^<[=!]/.test(regex.slice(i + 2)) ? 4 : 3)),
          reads: 'a ? with nothing to repeat',
          fix: plain ? 'write (' : 'ctest looks neither ahead nor behind: select a little more',
        };
      }
    } else if (c === ')') {
      if (--open < 0) return { part: c, reads: 'the end of no group', fix: 'write \\)' };
    } else if (c === '{')
      return {
        part: /^\{[^}]*\}?/.exec(regex.slice(i))?.[0] ?? c,
        reads: 'plain characters',
        fix: 'write out what repeats, xx for x{2}: no test has a brace in its name',
      };
    else if (/[*+?]/.test(c)) {
      if (nothing)
        return { part: c, reads: 'a repeat of nothing', fix: `write \\${c}, or drop it` };
      if (next !== undefined && /[*+?]/.test(next))
        return { part: c + next, reads: 'a repeat of a repeat', fix: `write ${c}` };
    }
    nothing = c === '(' || c === '|' || c === '^';
  }
  return open > 0
    ? { part: '(', reads: 'a group that nothing ends', fix: 'close it with )' }
    : undefined;
}

/** Why ctest does not read `regex` as whoever wrote it, or undefined: then JavaScript reads it alike. */
export function unreadable(regex: string): string | undefined {
  const fault = faultOf(regex);
  if (fault === undefined) return undefined;
  const { part, reads, fix } = fault;
  return `ctest reads '${part}' in '${regex}' as ${reads}. Fix: ${fix}`;
}

/** The index of the `)` that ends the group which opens at `from`, in a regex that is readable. */
function endOfGroup(regex: string, from: number): number {
  let open = 0;
  for (let i = from; i < regex.length; i++) {
    if (regex[i] === '\\') i++;
    else if (regex[i] === '[') i = regex.indexOf(']', i + 2);
    else if (regex[i] === '(') open++;
    else if (regex[i] === ')' && --open === 0) return i;
  }
  return regex.length;
}

/**
 * What every name that a regex of one branch (alternativesOf in ctest-list.ts) matches begins with:
 * `engine_mcp.` for `^(engine_mcp)\\.[TW]`. Undefined without a `^`: it may stand anywhere.
 */
export function literalStart(branch: string): string | undefined {
  const anchor = /^\(*\^/.exec(branch)?.[0];
  if (anchor === undefined) return undefined;
  const repeated = (at: number) => /[*?]/.test(branch[at] ?? '');
  let start = '';
  for (let i = anchor.length; i < branch.length; i++) {
    const c = branch[i] as string;
    if (c === '(') {
      const end = endOfGroup(branch, i);
      if (repeated(end + 1) || branch.slice(i, end).includes('|')) return start;
    } else if (/[|[.$^+]/.test(c)) return start;
    else if (c !== ')') {
      const plain = c === '\\' ? (branch[++i] as string) : c;
      if (repeated(i + 1)) return start;
      start += plain;
    }
  }
  return start;
}
