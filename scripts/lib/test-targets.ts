/**
 * Which test binaries hold a test that `ctest -R <regex>` selects, read from the
 * sources: `bin/dev test private_dir` should not build sixty suites to run one.
 * Discovered ctest names are `<target>.` plus the gtest name (tests/CMakeLists.txt).
 * Explicit aliases of known suites can be scoped too. An unknown plain
 * registration answers `all`, never a guess.
 */
import { alternativesOf } from './ctest-list.ts';
import { ctestPattern } from './ctest-regex.ts';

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
        // So is what a function is handed there: `ValuesIn(both_ways({ {"a default", ..`.
        const listed =
          call === undefined ||
          new RegExp(`\\b${call}\\(\\)\\s*\\{\\s*static const\\b`).test(source) ||
          /ValuesIn\(\s*\w+\(\s*\{/.test(generator);
        if (!listed && !params.generators.includes(call)) return null;
        const tails = listed ? literalTails(source) : params.names;
        for (const tail of tails) names.push(`${target}.${prefix}/${suite}.${name}/${tail}`);
      }
    }
  }
  return names;
}

// The explicit acceptance registration in tests/engine/index/CMakeLists.txt.
const explicitTargets = new Map([['engine_cache_test.ulsp_18_csharp_arity', 'engine_cache_test']]);

/** `regex` is one that ctest reads as it was meant: `unreadable` in ctest-regex.ts has said so. */
export function selectTargets(
  regex: string,
  suites: Suite[],
  plainTests: string[],
  params: Params,
): Selection {
  const pattern = ctestPattern(regex);
  const named = suites.map((suite) => ({ target: suite.target, names: testNames(suite, params) }));
  for (const name of plainTests) {
    if (!pattern.test(name)) continue;
    const target = explicitTargets.get(name);
    if (target === undefined || !suites.some((suite) => suite.target === target)) {
      return { kind: 'all', reason: `${name} is not a gtest suite` };
    }
    named.push({ target, names: [name] });
  }
  const holding = (one: RegExp) =>
    named.filter(({ names }) => names?.some((name) => one.test(name)) ?? true);
  const dead = alternativesOf(regex).find((branch) => holding(ctestPattern(branch)).length === 0);
  if (dead !== undefined) return { kind: 'none', regex: dead };
  return { kind: 'targets', targets: [...new Set(holding(pattern).map((s) => s.target))].sort() };
}
