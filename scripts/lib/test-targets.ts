/**
 * Which test binaries hold a test that `ctest -R <regex>` selects, read from the
 * sources: `bin/dev test private_dir` should not build sixty suites to run one.
 * Every ctest name is `<target>.` plus the gtest name (tests/CMakeLists.txt), and
 * a TEST macro spells the rest. What cannot be read that way — a regex in a
 * dialect of its own, a test that is not gtest — answers `all`, never a guess.
 */

export interface Suite {
  target: string;
  /** The text of each of its sources. */
  sources: string[];
  /** ULSP_UPDATE_GOLDEN=1 makes it rewrite its expected files. */
  golden: boolean;
}

export type Selection =
  | { kind: 'targets'; targets: string[] }
  | { kind: 'all'; reason: string }
  | { kind: 'none'; regex: string };

/** What a value-parameterised test may be called after its last slash. */
export interface Params {
  /** Generator functions whose values are names in `names`. */
  generators: string[];
  names: string[];
}

const TEST = /^[ \t]*(?:TYPED_)?TEST(_F|_P)?\(\s*(\w+)\s*,\s*(\w+)\s*\)/gm;
const INSTANTIATE =
  /^[ \t]*INSTANTIATE_(?:TYPED_)?TEST_SUITE_P\(\s*(\w*)\s*,\s*(\w+)\s*,([^;]*);/gm;

/** gtest's own index names, the file's string literals as written and as a name generator bends them. */
function literalTails(source: string): string[] {
  const words = [...source.matchAll(/"((?:[^"\\\n]|\\.)*)"/g)].map((m) => m[1] ?? '');
  return [
    ...Array.from({ length: 100 }, (_, i) => String(i)),
    ...words.flatMap((w) => [w, w.replace(/\W/g, '_'), w.replace(/\W/g, '')]),
  ];
}

/**
 * The names of a `Combine(...)`: every combination of its parameters, spelled by a name
 * generator, a lambda or a function of the file, that only joins literals, `std::get<N>(..)`
 * and `std::to_string(std::get<N>(..))` with `+`. Null for any other generator or parameter:
 * what it does is C++, not read here.
 */
function combinedTails(generator: string, source: string, params: Params): string[] | null {
  const [, listed = '', lambda, named] =
    /^\s*(?:::)?testing::Combine\(([\s\S]*)\),\s*(?:\[\]\([^)]*\)\s*\{\s*return\s+([\s\S]*)|(\w+)\)\s*)$/.exec(
      generator,
    ) ?? [];
  const name =
    lambda ??
    new RegExp(`\\b${named}\\([^)]*\\)\\s*\\{\\s*return\\s+([^;]*);\\s*\\}`).exec(source)?.[1] ??
    '';
  const values: string[][] = [];
  const rest = listed.replace(
    /(?:::)?testing::(?:ValuesIn\((\w+)\(\)\)|Values\(([^()]*)\))/g,
    (_, call?: string, list = '') => {
      const literals = [...list.matchAll(/"(\w+)"|\b(\d+)[uU]?\b/g)].map((m) => m[1] ?? m[2] ?? '');
      const whole = list.replace(/"\w+"|\b\d+[uU]?\b/g, '').replace(/[\s,]/g, '') === '';
      if (call !== undefined) values.push(params.generators.includes(call) ? params.names : []);
      else values.push(whole ? literals : []);
      return '';
    },
  );
  if (!/^[\s,]*$/.test(rest) || values.length === 0 || values.some((v) => v.length === 0)) {
    return null;
  }
  const get = /^(?:std::to_string\(std::get<(\d+)>\([\w.]+\)\)|std::get<(\d+)>\([\w.]+\))$/;
  let tails: Array<{ text: string; chosen: Map<number, string> }> = [
    { text: '', chosen: new Map() },
  ];
  for (const term of name.trim().split(/\s*\+\s*/)) {
    const literal = /^"(\w*)"$/.exec(term)?.[1];
    const got = get.exec(term);
    const at = Number(got?.[1] ?? got?.[2]);
    if (literal === undefined && values[at] === undefined) return null;
    tails = tails.flatMap(({ text, chosen }) => {
      if (literal !== undefined) return [{ text: text + literal, chosen }];
      const known = chosen.get(at);
      const options = known === undefined ? (values[at] ?? []) : [known];
      return options.map((v) => ({ text: text + v, chosen: new Map(chosen).set(at, v) }));
    });
  }
  return tails.map(({ text }) => text);
}

/** Every ctest name in `suite`, or null when one of its names is decided at run time. */
export function testNames({ target, sources }: Suite, params: Params): string[] | null {
  const names: string[] = [];
  for (const source of sources) {
    const instances = [...source.matchAll(INSTANTIATE)];
    for (const [, kind, suite = '', name = ''] of source.matchAll(TEST)) {
      if (kind !== '_P') {
        names.push(`${target}.${suite}.${name}`);
        continue;
      }
      const mine = instances.filter((i) => i[2] === suite);
      if (mine.length === 0) return null;
      for (const [, prefix, , generator = ''] of mine) {
        if (/\bCombine\(/.test(generator)) {
          const tails = combinedTails(generator, source, params);
          if (tails === null) return null;
          for (const tail of tails) names.push(`${target}.${prefix}/${suite}.${name}/${tail}`);
          continue;
        }
        const call = /ValuesIn\(\s*(\w+)\(/.exec(generator)?.[1];
        // `cases() { static const std::vector<Case> kCases{ {"TypeScript", ..`: a list in the text.
        const listed =
          call === undefined ||
          new RegExp(`\\b${call}\\(\\)\\s*\\{\\s*static const\\b`).test(source);
        if (!listed && !params.generators.includes(call)) return null;
        const tails = listed ? literalTails(source) : params.names;
        for (const tail of tails) names.push(`${target}.${prefix}/${suite}.${name}/${tail}`);
      }
    }
  }
  return names;
}

/** CMake's regex and JavaScript's agree on these; anything else is not evaluated here. */
const SHARED_SYNTAX = /^(?:[^\\({[]|\\[.+*?^$|()[\]\\]|\((?!\?)|\[(?!:)[^\\[]*\])*$/;

/**
 * `regex` once for each branch of its first alternation, at the top or in a group: `^(a|b)\\.` is
 * `^(a)\\.` and `^(b)\\.`. Of a regex with none, itself. A branch that matches nothing is a suite
 * somebody named and never ran, and its absence among the failures reads as a pass.
 */
export function alternativesOf(regex: string): string[] {
  interface Group {
    from: number;
    bars: number[];
    to: number;
  }
  const whole: Group = { from: 0, bars: [], to: regex.length };
  const open = [whole];
  const groups = [whole];
  for (let i = 0; i < regex.length; i++) {
    const c = regex[i];
    if (c === '\\') i++;
    else if (c === '[') i = Math.max(i, regex.indexOf(']', i + 2));
    else if (c === '(') {
      open.push({ from: i + 1, bars: [], to: regex.length });
      groups.push(open.at(-1) as Group);
    } else if (c === '|') open.at(-1)?.bars.push(i);
    else if (c === ')' && open.length > 1) (open.pop() as Group).to = i;
  }
  const first = groups.find(({ bars }) => bars.length > 0);
  if (first === undefined) return [regex];
  const { from, bars, to } = first;
  return [from - 1, ...bars].map(
    (bar, i) => regex.slice(0, from) + regex.slice(bar + 1, bars[i] ?? to) + regex.slice(to),
  );
}

export function selectTargets(
  regex: string,
  suites: Suite[],
  plainTests: string[],
  params: Params,
): Selection {
  if (!SHARED_SYNTAX.test(regex)) return { kind: 'all', reason: 'CMake-only regex syntax' };
  let pattern: RegExp;
  try {
    pattern = new RegExp(regex);
  } catch {
    return { kind: 'all', reason: 'not a regex JavaScript can read' };
  }
  const plain = plainTests.find((name) => pattern.test(name));
  if (plain !== undefined) return { kind: 'all', reason: `${plain} is not a gtest suite` };
  const chosen = new Set<string>();
  for (const branch of alternativesOf(regex)) {
    const one = new RegExp(branch);
    const holds = (suite: Suite) =>
      testNames(suite, params)?.some((name) => one.test(name)) ?? true;
    const targets = suites.filter(holds).map((suite) => suite.target);
    if (targets.length === 0) return { kind: 'none', regex: branch };
    for (const target of targets) chosen.add(target);
  }
  return { kind: 'targets', targets: [...chosen].sort() };
}
