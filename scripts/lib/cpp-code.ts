/**
 * C/C++ source as code: comments dropped, one output line per input line. A
 * `//` or `/*` inside a string, a char or a raw string literal is the
 * literal's, not a comment: `"https://"` hides nothing after it. `literals`
 * says what is left of a literal: kept whole, or its quotes around blanks (a
 * guard looking for calls never reads one in a message).
 *
 * Each text is read once, for both: eighteen guards ask it of the same sources.
 */
export function cppCodeLines(text: string, literals: 'keep' | 'blank' = 'keep'): readonly string[] {
  let code = read.get(text);
  if (code === undefined) {
    code = codeLines(text);
    read.set(text, code);
  }
  return code[literals];
}

type Code = Record<'keep' | 'blank', readonly string[]>;
const read = new Map<string, Code>();

function codeLines(text: string): Code {
  const keep: string[] = [];
  const blank: string[] = [];
  let line = '';
  let blanked = '';
  const code = (part: string) => {
    line += part;
    blanked += part;
  };
  const put = (c: string, literal: boolean) => {
    if (c === '\n') {
      keep.push(line);
      blank.push(blanked);
      line = '';
      blanked = '';
    } else {
      line += c;
      blanked += literal ? ' ' : c;
    }
  };
  let i = 0;
  while (i < text.length) {
    // Plain code up to the next character that may start something else, copied in one go.
    SPECIAL.lastIndex = i;
    const next = SPECIAL.exec(text)?.index ?? text.length;
    if (next > i) {
      code(text.slice(i, next));
      i = next;
      continue;
    }
    const c = text[i] as string;
    if (text.startsWith('//', i)) {
      // A splice (`\` ending the line) continues the comment on the next.
      while (i < text.length && text[i] !== '\n') {
        const splice = spliceAt(text, i);
        if (splice > 0) {
          put('\n', false);
          i += splice;
        } else {
          i += 1;
        }
      }
      continue;
    }
    if (text.startsWith('/*', i)) {
      // A blank where it stood: `return/**/x` is two tokens.
      const end = text.indexOf('*/', i + 2);
      const stop = end < 0 ? text.length : end + 2;
      put(' ', false);
      for (; i < stop; i += 1) if (text[i] === '\n') put('\n', false);
      continue;
    }
    const opening = c === 'R' ? rawOpening(text, i) : undefined;
    if (opening !== undefined) {
      // Its prefix (`u8`, `u`, `U`, `L`) was copied as code already.
      const close = `)${opening}"`;
      const end = text.indexOf(close, i + opening.length + 3);
      const stop = end < 0 ? text.length : end + close.length;
      code(`R"${opening}(`);
      for (i += opening.length + 3; i < stop - close.length; i += 1) put(text[i], text[i] !== '\n');
      code(close);
      i = stop;
      continue;
    }
    if (c === '"' || (c === "'" && charQuote(text, i))) {
      put(c, false);
      for (i += 1; i < text.length && text[i] !== c && text[i] !== '\n'; i += 1) {
        const splice = spliceAt(text, i);
        if (splice > 0) {
          put('\n', false); // the literal goes on, on the next line
          i += splice - 1;
          continue;
        }
        if (text[i] === '\\' && i + 1 < text.length && text[i + 1] !== '\n') {
          put(text[i], true);
          i += 1;
        }
        put(text[i], true);
      }
      if (text[i] === c) {
        put(c, false);
        i += 1;
      }
      continue;
    }
    put(c, false);
    i += 1;
  }
  keep.push(line);
  blank.push(blanked);
  return { keep, blank };
}

/** Where something other than plain code may start: a comment, a literal, a line end. */
const SPECIAL = /[/"'R\n]/g;

/**
 * The delimiter of the raw string literal whose `R` is at `i` (`R"delim(`), or undefined when
 * this `R` opens none. Its prefix, when it has one, stands right before and must not end a
 * longer name: `u8R"(` opens one, `xR"(` and `x8R"(` do not.
 */
function rawOpening(text: string, i: number): string | undefined {
  const raw = /^R"([^()\\\s]{0,16})\(/.exec(text.slice(i, i + 20));
  if (!raw) return undefined;
  const opens = ['u8', 'u', 'U', 'L', ''].some((prefix) => {
    const start = i - prefix.length;
    return (
      start >= 0 &&
      text.startsWith(prefix, start) &&
      (start === 0 || !/\w/.test(text[start - 1] as string))
    );
  });
  return opens ? raw[1] : undefined;
}

/** The length of a line splice (`\` then a line end) at `i`; 0 when there is none. */
function spliceAt(text: string, i: number): number {
  if (text[i] !== '\\') return 0;
  if (text[i + 1] === '\n') return 2;
  return text[i + 1] === '\r' && text[i + 2] === '\n' ? 3 : 0;
}

/**
 * Whether the `'` at `i` opens a char: after a digit it is a digit separator
 * (`1'000`), unless the digit ends a literal's prefix (`u8'x'`).
 */
function charQuote(text: string, i: number): boolean {
  if (!/[0-9A-Fa-f]/.test(text[i - 1] ?? '')) return true;
  return /(?:^|[^\w])u8$/.test(text.slice(Math.max(0, i - 3), i));
}
