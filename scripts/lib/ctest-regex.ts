/**
 * What ctest reads in a regex: CMake's own dialect, `^ $ . [ ] * + ? | ( )` and a backslash that
 * makes the next character plain (kwsys RegularExpression.cxx, the same for `string(REGEX)`).
 * `\d` is the letter d there, `x{2}` is an x and three signs, `[]a]` is a set of two, and a regex that
 * it cannot compile selects nothing. None of it is an error of ctest's: it lists no test, after a build
 * of everything.
 *
 * It is read here once, for who asks whether ctest reads it as it was meant, for what matches it in
 * JavaScript, and for what a match begins with. Only the first is for whoever types one: a property of
 * a test (PASS_REGULAR_EXPRESSION) says what CMake reads. ctest-regex.test.ts asks CMake itself.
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

/** Where ctest reads another thing than whoever wrote it, or does not compile it. */
class Fault extends Error {
  constructor(
    /** The part of the regex that is meant. */
    readonly part: string,
    /** What ctest makes of it. */
    readonly reads: string,
    readonly fix: string,
  ) {
    super(`'${part}' is ${reads}`);
  }
}

/** What to do where ctest reads a regex, and as something else than it says elsewhere. */
type Otherwise = (part: string, reads: string, fix: string) => void;

/** A regex that ctest does not compile. */
export class CtestRegexError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'CtestRegexError';
  }
}

/** One thing that a regex matches, and how often. */
interface Piece {
  /** What says it in JavaScript, without its repeat. */
  js: string;
  repeat: '' | '*' | '+' | '?';
  /** The character, where it is one alone. */
  char?: string;
  /** `^` and `$`, which match no character. */
  anchor?: '^' | '$';
  /** The branches, where it is a group. */
  group?: Piece[][];
}

/** `*` and `+` of such a thing is what ctest does not compile. */
const mayBeNothing = ({ repeat, anchor, group }: Piece): boolean =>
  repeat === '*' ||
  repeat === '?' ||
  anchor !== undefined ||
  (group?.some((branch) => branch.every(mayBeNothing)) ?? false);

/** The index of the `]` that ends the set which opens at `from`; -1 without one. */
export const endOfSet = (regex: string, from: number): number =>
  // A `]` that comes first is one of the characters.
  regex.indexOf(']', from + (regex[from + 1] === '^' ? 3 : 2));

/** The set `[..]` in JavaScript, which reads `[]` as one of nothing and `[^]` as one of everything. */
function setOf(set: string, otherwise: Otherwise): string {
  const named = /\[[:.=]\w+[:.=]$/.exec(set.slice(0, -1))?.[0];
  if (named !== undefined) otherwise(`${named}]`, 'its characters', 'write them out, as [A-Za-z]');
  if (set.includes('\\')) otherwise(set, 'a backslash too', 'write the character without one');
  const [, not = '', characters = ''] = /^\[(\^?)([\s\S]*)\]$/.exec(set) ?? [];
  const plain = (at: number) => (characters[at] as string).replace(/[\\\]^-]/g, '\\$&');
  let js = '';
  let ended = -1;
  for (let at = 0; at < characters.length; at++) {
    // A `-` that comes first or last is one of the characters.
    if (characters[at] !== '-' || at === 0 || at === characters.length - 1) {
      js += plain(at);
      continue;
    }
    const range = characters.slice(at - 1, at + 2);
    const fix = 'write each range from its lower end, and a - last';
    if ((range[0] as string) > (range[2] as string)) throw new Fault(range, 'no range', fix);
    // `[a-c-e]`: ctest goes on from the c, JavaScript takes the second `-` for a character.
    if (at - 1 === ended) otherwise(characters.slice(at - 3, at), 'no range', fix);
    js += `${plain(at - 1)}-${plain(++at)}`;
    ended = at;
  }
  return `[${not}${js}]`;
}

/** The branches of `regex` as ctest has them; throws a Fault for one that it does not compile. */
function read(regex: string, otherwise: Otherwise = () => {}): Piece[][] {
  let at = 0;
  const atom = (): Omit<Piece, 'repeat'> => {
    const c = regex[at++] as string;
    if (c === '^' || c === '$') return { js: c, anchor: c };
    if (c === '.') return { js: '[^]' };
    if (c === '\\') {
      const next = regex[at++];
      if (next === undefined)
        throw new Fault(c, 'an escape of nothing', 'write \\\\ for a backslash');
      if (!/\w/.test(next)) return { js: c + next, char: next };
      otherwise(c + next, `the plain character '${next}'`, `write ${CLASSES[next] ?? next}`);
      return { js: next, char: next };
    }
    if (c === '[') {
      const end = endOfSet(regex, at - 1);
      if (end < 0)
        throw new Fault(regex.slice(at - 1), 'a set that nothing ends', 'close it with ]');
      const set = regex.slice(at - 1, end + 1);
      at = end + 1;
      return { js: setOf(set, otherwise) };
    }
    if (c === '(') {
      if (regex[at] === '?') {
        const plain = regex[at + 1] === ':';
        throw new Fault(
          regex.slice(at - 1, at + (/^<[=!]/.test(regex.slice(at + 1)) ? 3 : 2)),
          'a ? with nothing to repeat',
          plain ? 'write (' : 'ctest looks neither ahead nor behind: select a little more',
        );
      }
      const group = branches();
      if (regex[at] !== ')') throw new Fault('(', 'a group that nothing ends', 'close it with )');
      at++;
      return { js: `(${written(group)})`, group };
    }
    if (c === '{') {
      otherwise(
        /^\{[^}]*\}?/.exec(regex.slice(at - 1))?.[0] ?? c,
        'plain characters',
        'write out what repeats, xx for x{2}: no test has a brace in its name',
      );
      return { js: '\\{', char: c };
    }
    if (/[*+?]/.test(c)) throw new Fault(c, 'a repeat of nothing', `write \\${c}, or drop it`);
    return { js: c, char: c };
  };
  const piece = (): Piece => {
    const from = at;
    const one: Piece = { ...atom(), repeat: '' };
    const [repeat = ''] = /^[*+?]/.exec(regex.slice(at)) ?? [];
    if (repeat === '') return one;
    const next = regex[++at] ?? '';
    if (/[*+?]/.test(next))
      throw new Fault(repeat + next, 'a repeat of a repeat', `write ${repeat}`);
    if (one.anchor !== undefined) {
      const nothing = [repeat, 'a repeat of nothing', `write \\${repeat}, or drop it`] as const;
      if (repeat !== '?') throw new Fault(...nothing);
      otherwise(...nothing);
      return { ...one, js: `(?:${one.js})`, repeat };
    }
    if (repeat !== '?' && mayBeNothing(one))
      throw new Fault(
        regex.slice(from, at),
        'a repeat of what may be nothing',
        `drop the ${repeat}, or what lets the group be empty`,
      );
    return { ...one, repeat: repeat as Piece['repeat'] };
  };
  const branch = (): Piece[] => {
    const pieces: Piece[] = [];
    while (at < regex.length && !/[|)]/.test(regex[at] as string)) pieces.push(piece());
    return pieces;
  };
  const branches = (): Piece[][] => {
    const all = [branch()];
    while (regex[at] === '|') {
      at++;
      all.push(branch());
    }
    return all;
  };
  const all = branches();
  if (at < regex.length) throw new Fault(')', 'the end of no group', 'write \\)');
  return all;
}

const written = (branches: readonly Piece[][]): string =>
  branches.map((pieces) => pieces.map(({ js, repeat }) => js + repeat).join('')).join('|');

const told = (regex: string, { part, reads, fix }: Pick<Fault, 'part' | 'reads' | 'fix'>) =>
  `ctest reads '${part}' in '${regex}' as ${reads}. Fix: ${fix}`;

/** Why ctest does not read `regex` as whoever typed it meant it; undefined when it does. */
export function unreadable(regex: string): string | undefined {
  try {
    read(regex, (...as) => {
      throw new Fault(...as);
    });
    return undefined;
  } catch (error) {
    if (!(error instanceof Fault)) throw error;
    return told(regex, error);
  }
}

/** The bytes of `text`, each as a character: what ctest compares. And the way back, for a message. */
const bytesOf = (text: string) => Buffer.from(text, 'utf8').toString('latin1');
const textOf = (bytes: string) => Buffer.from(bytes, 'latin1').toString('utf8');

/**
 * `regex` in JavaScript: it matches what ctest matches, byte by byte, so an `é` is two of `.`. Throws for
 * one that ctest does not compile.
 */
export function ctestPattern(regex: string): { test(text: string): boolean } {
  try {
    const pattern = new RegExp(written(read(bytesOf(regex))));
    return { test: (text) => pattern.test(bytesOf(text)) };
  } catch (error) {
    if (!(error instanceof Fault)) throw error;
    const { part, reads, fix } = error;
    throw new CtestRegexError(told(regex, { part: textOf(part), reads, fix }));
  }
}

/** Whether each match of `pieces` has its `^`, so that what follows is at the start of the name. */
function anchored([first]: readonly Piece[]): boolean {
  if (first === undefined || first.repeat === '*' || first.repeat === '?') return false;
  const [only, ...others] = first.group ?? [];
  return first.anchor === '^' || (only !== undefined && others.length === 0 && anchored(only));
}

/** The characters that each match of `pieces` begins with, and whether they are all of it. */
function lead(pieces: readonly Piece[]): { text: string; whole: boolean } {
  let text = '';
  for (const { char, anchor, group, repeat } of pieces) {
    // It may be left out, or be another thing.
    if (repeat === '*' || repeat === '?' || (group?.length ?? 1) > 1) return { text, whole: false };
    if (anchor === '^' && text === '') continue;
    const inside = group?.[0] && lead(group[0]);
    if (char === undefined && inside === undefined) return { text, whole: false };
    text += char ?? inside?.text;
    if (repeat === '+' || inside?.whole === false) return { text, whole: false };
  }
  return { text, whole: true };
}

/**
 * What every name that a regex of one branch (alternativesOf in ctest-list.ts) matches begins with:
 * `engine_mcp.` for `^(engine_mcp)\\.[TW]`. Undefined where a match may do without the `^`: it may
 * stand anywhere, and so for `(^engine)?_mcp`, whose group may be left out.
 */
export function literalStart(branch: string): string | undefined {
  const [only, ...others] = read(branch);
  return only !== undefined && others.length === 0 && anchored(only) ? lead(only).text : undefined;
}
