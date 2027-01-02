/**
 * A function of a namespace that two files define is an error of C++ that the linkers of Linux and
 * macOS say nothing of when one of the two is `inline`: they take either. The one of Windows ends
 * there, after half an hour of a build, and where the two differ every platform calls the wrong one.
 *
 * Of a type nobody says anything at all: two headers that no file includes together each have a `struct
 * Written`, and the linker keeps one destructor and one `std::vector<Written>` for both. Two branches
 * that were green brought one each (2027-01-02), and every rename in an editor ended the server.
 *
 * SCANNED: what is defined at the start of a line, in a named namespace, in the sources of the
 * products. Two files that are each a platform's (`_posix`, `_win`, a watcher) may both have it.
 * Fix: keep one, in the header that says what it is, and include that; or put a file's own into its
 * unnamed namespace.
 */
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';

export const name = 'one-definition';
export const describe = 'no two files define the same function or type of a namespace';

const PLATFORM = /(?:_(?:posix|unix|linux|mac|win)|\/(?:inotify|fsevents|rdcw))\.[ch]pp$/;
/** A namespace that opens or ends at the start of a line, as clang-format writes it, a type, or a function. */
const PART =
  /^namespace ([\w:]*) ?\{$|^\} \/\/ namespace.*$|^(?:struct|class|union|enum(?: class| struct)?) (?:\[\[\w+\]\] )?(?<type>\w+)(?: final)?(?: : [^;{]+)? ?\{|^(?!\s|template\b|friend\b|return\b)([^\n;{}()=#/]*[\s&*>])?([A-Za-z_]\w*)\(((?:[^(){};]|\([^()]*\))*)\)\s*(?:noexcept\s*)?\{/gm;

/** What ends a type: no name of a parameter. */
const OF_A_TYPE =
  /^(?:const|volatile|void|bool|char|char8_t|short|int|long|float|double|signed|unsigned|auto)$/;
/** What a type begins with, and is none alone. */
const NO_TYPE = /^(?:(?:const|volatile|struct|class|enum|typename)\s*)*$/;

/** `const Row& row` → `const Row&`, and `const Row`, which has no name, as it is. */
function unnamed(parameter: string): string {
  const [name = ''] = /(?<=[\s&*>])\w+$/.exec(parameter) ?? [];
  const type = parameter.slice(0, parameter.length - name.length);
  return OF_A_TYPE.test(name) || NO_TYPE.test(type) ? parameter : type;
}

/** `std::string_view path, int n = 3` → `std::string_view,int`. */
function types(parameters: string): string {
  const parts: string[] = [''];
  let depth = 0;
  for (const c of parameters) {
    if ('<(['.includes(c)) depth++;
    if ('>)]'.includes(c)) depth--;
    if (c === ',' && depth === 0) parts.push('');
    else parts[parts.length - 1] += c;
  }
  return parts
    .map((part) => part.replace(/=.*$/s, '').replace(/\/\*.*?\*\//gs, ''))
    .map((part) => unnamed(part.trim()))
    .map((part) =>
      part
        .replace(/\s+/g, ' ')
        .replace(/ ?([&*<>,]) ?/g, '$1')
        .trim(),
    )
    .join(',');
}

/** What `text` defines for others: `ulsp::indexer::directory_of(std::string_view)`, `ulsp::indexer::Row`, and its line. */
export function definitions(text: string): Map<string, number> {
  const found = new Map<string, number>();
  const within: string[] = [];
  const lineOf = (at: number) => text.slice(0, at).split('\n').length;
  const code = text.replace(/\/\*.*?\*\//gs, (comment) => comment.replace(/[^\n]/g, ' '));
  for (const part of code.matchAll(PART)) {
    const [whole, namespace, type, before = '', called, parameters = ''] = part;
    const own = within.length === 0 || within.includes('');
    if (namespace !== undefined) within.push(namespace);
    else if (type !== undefined) {
      if (!own) found.set([...within, type].join('::'), lineOf(part.index));
    } else if (called === undefined) within.pop();
    // A file's own, wherever the word stands: behind an attribute, or behind `inline`.
    else if (!own && !/\bstatic\b/.test(before)) {
      const at = part.index + whole.indexOf(`${called}(`);
      found.set(`${within.join('::')}::${called}(${types(parameters)})`, lineOf(at));
    }
  }
  return found;
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const first = new Map<string, string>();
  const findings: Finding[] = [];
  for (const file of [
    ...tree.files('{engine,analysis,graph-lite,daemon,cli}/**/*.{cpp,hpp}'),
  ].sort()) {
    for (const [what, line] of definitions(tree.text(file))) {
      const other = first.get(what);
      if (other === undefined) first.set(what, file);
      else if (!PLATFORM.test(file) || !PLATFORM.test(other)) {
        findings.push({
          file,
          line,
          message:
            `defines ${what}, and so does ${other}: the linker takes either for both, and that of ` +
            'Windows refuses a function. Keep one and include it, give one another name, or put it into ' +
            'the unnamed namespace of its file. ' +
            'Guard: scripts/lint/one-definition.ts',
        });
      }
    }
  }
  return findings;
}
