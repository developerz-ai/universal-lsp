/**
 * What a CMakeLists.txt says about HOW code is built, without the list of what is: adding a
 * source or a suite is the commonest edit there is, and it changes no flag, no option and
 * nothing one platform alone reads.
 *
 * Left out: comments, blank space, and, outside every block (`if`, `foreach`, `function`,
 * `macro`), the sources a command of LISTS builds a target from. Everywhere else the name of a
 * source counts: `set_source_files_properties` says how that one is compiled. So does all of a
 * block: what `if(WIN32)` lists is exactly what one platform alone builds.
 */

/** A word of a CMake file: a comment, a quoted or bracket argument, a parenthesis, or a name. */
const WORD =
  /#\[(=*)\[[\s\S]*?\]\1\]|#[^\n]*|"(?:[^"\\]|\\[\s\S])*"|\[(=*)\[[\s\S]*?\]\2\]|[()]|[^\s()"#]+/g;
const SOURCE = /^[\w./-]+\.(?:c|cc|cpp|h|hpp)$/;
/** The commands whose sources are the list of what is built. */
export const LISTS = ['add_library', 'add_executable', 'target_sources', 'ulsp_add_test'];
/** `return` too, and nothing closes it: what follows stands in the condition that did not take it. */
const OPENS = /^(?:if|foreach|while|function|macro|return)$/;
const CLOSES = /^end(?:if|foreach|while|function|macro)$/;

/** What each argument of `ulsp_add_test` may hold in a suite that builds alike everywhere. */
const PLAIN: Record<string, RegExp> = {
  SOURCES: SOURCE,
  LINK: /^(?:(?:ulsp|vendor|graph-lite)::[\w-]+|(?:ulsp|graph_lite|analysis)_\w+)$/,
  LABELS: /^\w+$/,
  PROCESSORS: /^\d+$/,
  ISOLATED: /^"[^"]*"$/,
  LISTED_CASES: /^$/,
};

/** Of `(name SOURCES ... LINK ...)`: only sources, and only our own targets to link? */
function plain(args: readonly string[]): boolean {
  let key = '';
  return args.slice(2, -1).every((word) => {
    if (Object.hasOwn(PLAIN, word)) key = word;
    return word === key || (PLAIN[key]?.test(word) ?? false);
  });
}

interface Command {
  text: string;
  /** The suite it registers, outside every block and with nothing one system alone may lack. */
  suite?: string;
}

/**
 * Each command of a CMakeLists.txt, in order: its name, and its words with every parenthesis. CMake takes
 * ADD_TEST for add_test, so the name is in small letters here, whoever asks.
 */
export function callsOf(text: string): { name: string; args: string[] }[] {
  const words = [...text.matchAll(WORD)].map(([word]) => word).filter((word) => word[0] !== '#');
  const calls: { name: string; args: string[] }[] = [];
  for (let i = 0; i < words.length; ) {
    const name = (words[i] as string).toLowerCase();
    const args: string[] = [];
    let depth = 0;
    do {
      i++;
      if (words[i] === '(') depth++;
      if (words[i] === ')') depth--;
      if (words[i] !== undefined) args.push(words[i] as string);
    } while (depth > 0 && i < words.length);
    i++;
    calls.push({ name, args });
  }
  return calls;
}

function commands(text: string): Command[] {
  const found: Command[] = [];
  let blocks = 0;
  for (const { name, args } of callsOf(text)) {
    if (OPENS.test(name)) blocks++;
    else if (CLOSES.test(name)) blocks--;
    const listed = blocks === 0 && LISTS.includes(name);
    const kept = listed ? args.filter((word) => !SOURCE.test(word)) : args;
    const suite =
      listed && name === 'ulsp_add_test' && plain(args) ? { suite: args[1] as string } : {};
    found.push({ text: [name, ...kept].join(' '), ...suite });
  }
  return found;
}

export const buildRules = (text: string): string =>
  commands(text)
    .map((command) => command.text)
    .join('\n');

/**
 * Do both say the same, but for a plain suite only one of them registers? A library of one
 * system's, a variable or a generator expression among its arguments makes it a rule.
 */
export function sameRules(before: string, after: string): boolean {
  const [was, is] = [commands(before), commands(after)];
  const said = (mine: Command[], other: Command[]) => {
    const suites = new Set(other.map(({ suite }) => suite));
    return mine
      .filter(({ suite }) => suite === undefined || suites.has(suite))
      .map((command) => command.text)
      .join('\n');
  };
  return said(was, is) === said(is, was);
}
