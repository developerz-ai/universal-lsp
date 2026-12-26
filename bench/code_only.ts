// Source without comments and strings, for the text search in codegraph_bench.ts: a name left in it
// is code. Code inside a string (`${x()}` in TypeScript and Kotlin, `\(x())` in Swift, `{x()}` in a
// Python f-string) is code and stays.
//
// TypeScript is read by its own parser (typescript_code.ts). The others are read by rules, written for
// the repositories the bench reads. Held against Python's `ast` on 2026-12-26, the text search missed
// no called name of 30,064 in Django.
import { readTypeScript } from './typescript_code.ts';

/** How a string that has just been opened goes on. */
interface Quote {
  shut: string;
  /** What makes the next character plain text. Without one, a backslash is a backslash. */
  slash?: string;
  /** It may run over several lines. */
  lines?: boolean;
  /** What opens and what shuts code inside the string. */
  hole?: [string, string];
  /** Behind a `:` that no bracket holds, the rest of a hole is text, as in Python's `{x:>9}`. */
  format?: boolean;
}
interface Language {
  comment: '//' | '#';
  block?: 'flat' | 'nested';
  /** A character: a literal one expression can match whole. */
  whole?: RegExp;
  quotes: [open: RegExp, quote: (m: RegExpExecArray) => Quote][];
}

const CHAR = /'(?:\\.[^'\n]*|[^\\'\n])'/uy;
const plain = (slash = '\\'): Language['quotes'][number] => [/"/y, () => ({ shut: '"', slash })];
const LANGUAGES: Record<string, Language> = {
  go: {
    ...{ comment: '//', block: 'flat', whole: CHAR },
    quotes: [[/`/y, () => ({ shut: '`', lines: true })], plain()],
  },
  java: {
    ...{ comment: '//', block: 'flat', whole: CHAR },
    quotes: [[/"""/y, () => ({ shut: '"""', slash: '\\', lines: true })], plain()],
  },
  kt: {
    ...{ comment: '//', block: 'nested', whole: CHAR },
    quotes: [
      [/"""/y, () => ({ shut: '"""', lines: true, hole: ['${', '}'] })],
      [/"/y, () => ({ shut: '"', slash: '\\', hole: ['${', '}'] })],
    ],
  },
  swift: {
    ...{ comment: '//', block: 'nested' },
    quotes: [
      [
        /(#*)("""|")/y,
        ([, raw = '', quote = '']) => ({
          ...{ shut: quote + raw, slash: `\\${raw}`, lines: quote.length > 1 },
          hole: [`\\${raw}(`, ')'],
        }),
      ],
    ],
  },
  rs: {
    ...{ comment: '//', block: 'nested', whole: CHAR },
    quotes: [
      [/(?<!\w)(?:b|c)?r(#*)"/y, ([, raw = '']) => ({ shut: `"${raw}`, lines: true })],
      [/"/y, () => ({ shut: '"', slash: '\\', lines: true })],
    ],
  },
  py: {
    comment: '#',
    quotes: [
      [
        /(?:(?<!\w)([a-zA-Z]{1,2}))?("""|'''|"|')/y,
        ([, prefix = '', quote = '']) => ({
          ...{ shut: quote, slash: '\\', lines: quote.length > 1 },
          ...(/[ft]/i.test(prefix) ? { hole: ['{', '}'], format: true } : {}),
        }),
      ],
    ],
  },
};

/** What a scan kept, and where it stopped. */
type Scanned = [code: string, end: number];

/** `text` without comments and strings, by the rules of the language `path` ends in. */
export function codeOnly(text: string, path: string): string {
  const kind = path.slice(path.lastIndexOf('.') + 1);
  if (kind === 'ts' || kind === 'tsx') return readTypeScript(text, path).code;
  const language = LANGUAGES[kind];
  if (!language) throw new Error(`no rules for reading ${path}`);
  const at = (re: RegExp, i: number) => {
    re.lastIndex = i;
    return re.exec(text);
  };

  /** Code from `i` to the end, or to the `shut` that no `open` in it asked for. */
  const scan = (i: number, open = '', shut = '', format = false): Scanned => {
    let [out, depth, brackets] = ['', 0, 0];
    while (i < text.length) {
      const skipped = comment(i) ?? literal(i);
      if (skipped) {
        out += ` ${skipped[0]} `;
        i = skipped[1];
        continue;
      }
      const c = text.charAt(i++);
      if (format && c === ':' && brackets === 0) {
        const [code, end] = inside(i, { shut, lines: true, hole: [open, shut], format }) ?? ['', i];
        return [`${out} ${code}`, end];
      }
      if ('([{'.includes(c)) brackets++;
      else if (')]}'.includes(c)) brackets--;
      if (c === open) depth++;
      else if (c === shut && depth-- === 0) return [out, i];
      out += c;
    }
    return [out, i];
  };

  const comment = (i: number): Scanned | undefined => {
    if (text.startsWith(language.comment, i)) {
      const end = text.indexOf('\n', i);
      return ['', end < 0 ? text.length : end];
    }
    if (!language.block || !text.startsWith('/*', i)) return undefined;
    let depth = 0;
    for (const m of text.slice(i).matchAll(/\/\*|\*\//g)) {
      if (m[0] === '*/') depth--;
      else if (depth === 0 || language.block === 'nested') depth++;
      if (depth === 0) return ['', i + m.index + 2];
    }
    return ['', text.length];
  };

  const literal = (i: number): Scanned | undefined => {
    const whole = language.whole && at(language.whole, i);
    if (whole) return ['', i + whole[0].length];
    for (const [open, quote] of language.quotes) {
      const m = at(open, i);
      const found = m && inside(i + m[0].length, quote(m));
      if (found) return found;
    }
    return undefined;
  };

  /** The code inside a string opened just before `i`. Nothing when it never shuts: it was no string. */
  const inside = (i: number, { shut, slash, lines, hole, format }: Quote): Scanned | undefined => {
    let out = '';
    while (i < text.length) {
      if (text.startsWith(shut, i)) return [out, i + shut.length];
      // `{{` is a plain brace, but in a format it opens a hole that starts with a dictionary or a set.
      if (hole?.[0] === '{' && shut !== hole[1] && text.startsWith('{{', i)) i += 2;
      else if (hole && text.startsWith(hole[0], i)) {
        const [code, end] = scan(i + hole[0].length, hole[0].slice(-1), hole[1], format);
        out += ` ${code} `;
        i = end;
      } else if (slash && text.startsWith(slash, i))
        // Python's `\{` is a backslash and a hole.
        i += slash.length + (hole?.[0] === '{' && text[i + slash.length] === '{' ? 0 : 1);
      else if (!lines && text[i] === '\n') return undefined;
      else i++;
    }
    return undefined;
  };

  const [code] = scan(0);
  return kind === 'py' ? joined(code) : code;
}

/** Python as one line for each statement: a line break inside brackets or after `\` is a space. */
function joined(code: string): string {
  let depth = 0;
  return code.replace(/\\\r?\n|[()[\]{}\n]/g, (c) => {
    if ('([{'.includes(c)) depth++;
    else if (')]}'.includes(c)) depth--;
    else if (c !== '\n' || depth > 0) return ' ';
    return c;
  });
}
