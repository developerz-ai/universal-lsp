/**
 * A file that uses a name of the standard library names its header, itself or through a header
 * of ours.
 *
 * WHY THIS IS MECHANICAL: which standard header drags in which other one differs between
 * libstdc++, libc++ and the MSVC STL, and between two versions of one. A forgotten `<ranges>`
 * compiles on Linux and fails on macOS. The `dev` build does not even ask: its precompiled
 * header (cmake/BuildSpeed.cmake) has the common ones ready for every file. So the first
 * compiler to notice is the release build's on that system (release-build.yml).
 *
 * SCANNED: the product's C++ (graph-lite/, engine/, analysis/, daemon/, cli/), comments and
 * literals blanked. A table of the names we use, not the library: what is not in it is not
 * checked. Left out are the names every header of a container has to declare (`std::move`,
 * `std::pair`, `std::size_t`, `std::less`), where a finding would be a formality.
 */
import { posix } from 'node:path';
import { Glob } from 'bun';

import { cppCodeLines } from '../lib/cpp-code.ts';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';

export const name = 'std-includes';
export const describe =
  'a file names the header of each std:: name it uses, itself or through ours';

const SCAN = '{engine,analysis,graph-lite,daemon,cli}/**/*.{cpp,h,hpp}';
/** Where an `#include "…"` or `<…>` of ours is looked for, after the file's own directory. */
const INCLUDE_DIRS = [
  'engine/include',
  'engine/src',
  'analysis/include',
  'analysis/src',
  'graph-lite/include',
  'graph-lite/src',
];

/** Header → the names after `std::` it is included for: regular expressions, read from the start. */
const NAMES: Record<string, string> = {
  algorithm:
    '(?:ranges::)?(?:adjacent_find|all_of|any_of|binary_search|copy|copy_if|copy_n|count|count_if|' +
    'equal|equal_range|fill|fill_n|find|find_if|find_if_not|for_each|includes|inplace_merge|' +
    'is_sorted|lexicographical_compare|lower_bound|max_element|merge|min_element|mismatch|' +
    'none_of|nth_element|partition|partition_point|pop_heap|push_heap|remove_if|replace|reverse|' +
    'rotate|search|set_\\w+|sort|sort_heap|stable_partition|stable_sort|transform|unique|' +
    'upper_bound)|ranges::(?:max|min|minmax|move|remove)|max|min|minmax|clamp',
  array: 'array|to_array',
  atomic: 'atomic|atomic_\\w+|memory_order_\\w+',
  bit: 'bit_cast|bit_ceil|bit_width|countl_zero|countr_zero|endian|has_single_bit|popcount|rot[lr]',
  cctype:
    'is(?:alnum|alpha|cntrl|digit|graph|lower|print|punct|space|upper|xdigit)|tolower|toupper',
  charconv: 'from_chars|to_chars',
  chrono: 'chrono(?:_literals)?',
  cmath: 'fabs|floor|llround|log|log1p|log2|pow|sqrt',
  condition_variable: 'condition_variable(?:_any)?',
  cstdint: 'u?int(?:8|16|32|64|ptr|max)_t',
  cstdio:
    'f(?:close|error|flush|open|printf|puts|read|write)|fgets|printf|snprintf|FILE|std(?:err|in|out)',
  cstdlib: 'abort|exit|free|getenv|malloc|realloc|strtoull?',
  cstring: 'mem(?:chr|cmp|cpy|move|set)|str(?:chr|cmp|error|len|ncmp)',
  deque: 'deque',
  exception: 'current_exception|exception_ptr|rethrow_exception|set_terminate|terminate',
  filesystem: 'filesystem',
  format: 'format|format_to',
  fstream: '[io]?fstream',
  functional: 'bad_function_call|function|equal_to|greater|invoke|less_equal|ref',
  future: 'future|future_status|packaged_task|promise|shared_future',
  iterator:
    'advance|back_inserter|default_sentinel_t|distance|inserter|istreambuf_iterator|make_move_iterator|next|prev|ssize',
  limits: 'numeric_limits',
  list: 'list',
  map: '(?:multi)?map',
  memory:
    'construct_at|destroy_at|enable_shared_from_this|make_shared|make_unique\\w*|shared_ptr|unique_ptr|weak_ptr',
  memory_resource: 'pmr',
  mutex: 'call_once|lock_guard|mutex|once_flag|scoped_lock|unique_lock',
  numeric: 'accumulate|gcd|iota|lcm|midpoint|reduce',
  optional: 'bad_optional_access|make_optional|nullopt|optional',
  queue: 'priority_queue|queue',
  random: 'mt19937\\w*|random_device|uniform_\\w+',
  ranges: 'views|ranges::(?:\\w+_view|subrange|views)',
  regex: 'regex\\w*|match_results|[cs]match',
  semaphore: '(?:binary|counting)_semaphore',
  set: '(?:multi)?set',
  source_location: 'source_location',
  span: 'span',
  sstream: '[io]?stringstream',
  stdexcept: 'invalid_argument|length_error|logic_error|out_of_range|runtime_error',
  stop_token: 'nostopstate|stop_\\w+',
  string: 'getline|string|to_string|u8string|wstring',
  string_view: 'basic_string_view|(?:u8|w)?string_view',
  system_error: 'errc|error_code|generic_category|make_error_code|system_category|system_error',
  thread: 'jthread|this_thread|thread',
  tuple: 'forward_as_tuple|make_tuple|tie|tuple',
  type_traits: 'decay_t|is_\\w+_v|remove_\\w+_t|underlying_type_t',
  unordered_map: 'unordered_(?:multi)?map',
  unordered_set: 'unordered_(?:multi)?set',
  utility: 'as_const|exchange|unreachable',
  variant: 'bad_variant_access|get_if|holds_alternative|monostate|variant|visit',
  vector: 'vector',
};
/** Header → what the standard has it include, and so what it answers for as well. */
const INCLUDES: Record<string, string[]> = { ranges: ['iterator'] };

const PATTERNS = Object.entries(NAMES).map(
  ([header, names]) => [header, new RegExp(`^(?:${names})(?!\\w)`)] as const,
);
const USE = /\bstd::([\w:]+)/g;
const INCLUDE = /^[ \t]*#[ \t]*include[ \t]*(?:"([^"]+)"|<([^>]+)>)/gm;

/** The header a name after `std::` needs, asked of the table once a name. */
const known = new Map<string, string | undefined>();
function headerOf(path: string): string | undefined {
  if (!known.has(path)) known.set(path, PATTERNS.find(([, names]) => names.test(path))?.[0]);
  return known.get(path);
}

interface Source {
  /** The standard headers it includes. */
  std: string[];
  ours: string[];
  /** The first line that uses a name of each header. */
  uses: Map<string, { line: number; name: string }>;
}

function read(file: string, text: string, isOurs: (path: string) => boolean): Source {
  const source: Source = { std: [], ours: [], uses: new Map() };
  for (const [, quoted, angled] of text.matchAll(INCLUDE)) {
    const path = (quoted ?? angled) as string;
    const ours = [posix.dirname(file), ...INCLUDE_DIRS]
      .map((dir) => posix.join(dir, path))
      .find(isOurs);
    if (ours) source.ours.push(ours);
    else source.std.push(path, ...(INCLUDES[path] ?? []));
  }
  for (const [at, line] of cppCodeLines(text, 'blank').entries())
    for (const [used, path = ''] of line.matchAll(USE)) {
      const header = headerOf(path);
      if (header !== undefined && !source.uses.has(header))
        source.uses.set(header, { line: at + 1, name: used });
    }
  return source;
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tracked = new Set(new Glob(SCAN).scanSync({ cwd: root }));
  const sources = new Map<string, Source>();
  for (const file of tracked)
    sources.set(
      file,
      read(file, await Bun.file(`${root}/${file}`).text(), (path) => tracked.has(path)),
    );

  /** Every standard header `file` includes, through ours as well. */
  const reached = (file: string): Set<string> => {
    const std = new Set<string>();
    const seen = new Set<string>([file]);
    for (const next of seen) {
      const source = sources.get(next);
      for (const header of source?.std ?? []) std.add(header);
      for (const ours of source?.ours ?? []) seen.add(ours);
    }
    return std;
  };

  const findings: Finding[] = [];
  for (const file of [...tracked].sort()) {
    const std = reached(file);
    for (const [header, { line, name: used }] of sources.get(file)?.uses ?? [])
      if (!std.has(header))
        findings.push({
          file,
          line,
          message: `\`${used}\` with no \`#include <${header}>\`, here or in a header of ours it includes. Guard: scripts/lint/std-includes.ts`,
        });
  }
  return findings;
}
