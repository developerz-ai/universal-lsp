/**
 * C/C++ source as code: comments dropped, one output line per input line. A
 * `//` or `/*` inside a string, a char or a raw string literal is the
 * literal's, not a comment: `"https://"` hides nothing after it. `literals`
 * says what is left of a literal: kept whole, or its quotes around blanks (a
 * guard looking for calls never reads one in a message).
 */
export function cppCodeLines(text: string, literals: 'keep' | 'blank' = 'keep'): string[] {
  const out: string[] = [];
  let line = '';
  const put = (c: string, literal: boolean) => {
    if (c === '\n') {
      out.push(line);
      line = '';
    } else {
      line += literal && literals === 'blank' ? ' ' : c;
    }
  };
  let i = 0;
  while (i < text.length) {
    const c = text[i];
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
    const raw = /^(?:u8|[uUL])?R"([^()\\\s]{0,16})\(/.exec(text.slice(i, i + 24));
    if (raw && (i === 0 || !/\w/.test(text[i - 1]))) {
      const close = `)${raw[1]}"`;
      const end = text.indexOf(close, i + raw[0].length);
      const stop = end < 0 ? text.length : end + close.length;
      for (const q of raw[0]) put(q, false);
      for (i += raw[0].length; i < stop - close.length; i += 1) put(text[i], text[i] !== '\n');
      for (const q of close) put(q, false);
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
  out.push(line);
  return out;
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
