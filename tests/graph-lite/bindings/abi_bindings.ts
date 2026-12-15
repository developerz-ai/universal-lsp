/**
 * Reads what each language binding declares, and compares it with the header.
 *
 * A binding keeps its foreign-function declarations in ONE file. The three
 * table-driven ones (Python, Ruby, JavaScript) spell widths with the same
 * tokens — PTR, STR, I32, U16, U32, U64, I64, F64, USIZE, VOID — and the Rust
 * one is a real `extern "C"` block.
 */
import { Glob } from 'bun';
import type { AbiClass, AbiFunction } from './abi_header.ts';

export interface Bound {
  returns: AbiClass;
  params: AbiClass[];
}

export interface Binding {
  name: string;
  /** Directory of the binding, relative to the repository root. */
  root: string;
  /** The one file holding the declarations, relative to `root`. */
  abiFile: string;
  /** The wrapper's own sources, relative to `root`; the declarations file is excluded. */
  sources: string;
  parse(text: string): Map<string, Bound>;
  /** The wrapper source with comments removed: a mention is not a call. */
  code(source: string): string;
  /** What a call of `name` looks like in the wrapper's code. */
  callSite(name: string): RegExp;
}

const TOKENS = new Map<string, AbiClass>([
  ['PTR', 'ptr'],
  ['STR', 'ptr'],
  ['I32', 'i32'],
  ['U16', 'u16'],
  ['U32', 'u32'],
  ['U64', 'u64'],
  ['I64', 'i64'],
  ['F64', 'f64'],
  ['USIZE', 'usize'],
  ['VOID', 'void'],
]);

function token(text: string, where: string): AbiClass {
  const known = TOKENS.get(text.trim());
  if (!known) throw new Error(`${where}: '${text.trim()}' is not a width token`);
  return known;
}

function list(text: string): string[] {
  return text
    .split(',')
    .map((item) => item.trim())
    .filter(Boolean);
}

/** A table whose rows match `row`, with named groups name, returns and params. */
function table(row: RegExp): (text: string) => Map<string, Bound> {
  return (text) => {
    const bound = new Map<string, Bound>();
    for (const match of text.matchAll(row)) {
      const { name = '', returns = '', params = '' } = match.groups ?? {};
      bound.set(name, {
        returns: token(returns, name),
        params: list(params).map((item) => token(item, name)),
      });
    }
    return bound;
  };
}

const RUST_SCALARS = new Map<string, AbiClass>([
  ['c_int', 'i32'],
  ['u16', 'u16'],
  ['u32', 'u32'],
  ['u64', 'u64'],
  ['i64', 'i64'],
  ['f64', 'f64'],
  ['usize', 'usize'],
]);

/**
 * Reads an `extern "C"` block. A `pub type name = scalar;` alias is resolved
 * from its own declaration, so changing an alias's width changes every
 * signature that uses it.
 */
export function parseRust(text: string): Map<string, Bound> {
  const aliases = new Map<string, string>();
  for (const [, alias = '', target = ''] of text.matchAll(/\bpub type (\w+)\s*=\s*(\w+)\s*;/g)) {
    aliases.set(alias, target);
  }
  const classOf = (source: string, where: string): AbiClass => {
    const type = source.trim();
    if (type.startsWith('*')) return 'ptr';
    const known = RUST_SCALARS.get(aliases.get(type) ?? type);
    if (!known) throw new Error(`${where}: Rust type '${type}' has no width class`);
    return known;
  };
  const bound = new Map<string, Bound>();
  const declaration = /\bpub fn (graph_lite_\w+)\s*\(([^)]*)\)\s*(?:->\s*([^;]+))?;/g;
  for (const [, name = '', params = '', returns] of text.matchAll(declaration)) {
    bound.set(name, {
      returns: returns === undefined ? 'void' : classOf(returns, name),
      params: list(params).map((param) => classOf(param.slice(param.indexOf(':') + 1), name)),
    });
  }
  return bound;
}

/** `//` and block comments, as TypeScript and Rust write them. */
function withoutSlashComments(source: string): string {
  return source.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/.*$/gm, '');
}

/** `#` comments and docstrings. A `#` inside a string would hide code, never invent a call. */
function withoutPythonComments(source: string): string {
  return source.replace(/"""[\s\S]*?"""/g, '').replace(/#.*$/gm, '');
}

/** `#` comments; `#{` is interpolation, not a comment. */
function withoutRubyComments(source: string): string {
  return source.replace(/(^|\s)#(?!\{).*$/gm, '$1');
}

export const BINDINGS: Binding[] = [
  {
    name: 'python',
    root: 'bindings/python',
    abiFile: 'graph_lite/_abi.py',
    sources: 'graph_lite/**/*.py',
    parse: table(/"(?<name>graph_lite_\w+)":\s*\(\s*(?<returns>\w+),\s*\[(?<params>[^\]]*)\]/g),
    code: withoutPythonComments,
    // A dispatch -- call("graph_lite_x", ...) or lib().graph_lite_x(...) -- or a value in a
    // table of names that is dispatched from (`key: "graph_lite_x"`, `_name = "graph_lite_x"`).
    // A bare string elsewhere is a label for an error message, not a call.
    callSite: (name) =>
      new RegExp(`\\bcall\\(\\s*"${name}"|\\.${name}\\s*\\(|\\w\\s*[:=]\\s*"${name}"`),
  },
  {
    name: 'ruby',
    root: 'bindings/ruby',
    abiFile: 'lib/graph_lite/abi.rb',
    sources: 'lib/**/*.rb',
    parse: table(/\b(?<name>graph_lite_\w+):\s*\[\s*(?<returns>\w+),\s*\[(?<params>[^\]]*)\]/g),
    code: withoutRubyComments,
    // A name is dispatched only as a Symbol -- ABI.call(:graph_lite_x, ...), a helper given
    // one, or a table of them. Labels for error messages are Strings.
    callSite: (name) => new RegExp(`:${name}\\b`),
  },
  {
    name: 'javascript',
    root: 'bindings/javascript',
    abiFile: 'src/abi.ts',
    sources: 'src/**/*.ts',
    code: withoutSlashComments,
    callSite: (name) => new RegExp(`\\.${name}\\s*\\(`),
    parse: table(
      /\b(?<name>graph_lite_\w+):\s*\{\s*args:\s*\[(?<params>[^\]]*)\],\s*returns:\s*(?<returns>\w+)/g,
    ),
  },
  {
    name: 'rust',
    root: 'bindings/rust',
    abiFile: 'graph-lite-sys/src/lib.rs',
    sources: 'graph-lite/src/**/*.rs',
    parse: parseRust,
    code: withoutSlashComments,
    callSite: (name) => new RegExp(`\\bsys::${name}\\s*\\(`),
  },
];

function shape(bound: Bound): string {
  return `(${bound.params.join(', ')}) -> ${bound.returns}`;
}

/**
 * Everything wrong with one binding, one line each; empty when it matches.
 * `usage` is the wrapper's source, where every entry point must be called.
 */
export function compare(
  binding: Pick<Binding, 'name' | 'code' | 'callSite'>,
  abi: AbiFunction[],
  bound: Map<string, Bound>,
  usage: string,
): string[] {
  const findings: string[] = [];
  const code = binding.code(usage);
  const exported = new Set(abi.map((fn) => fn.name));
  for (const fn of abi) {
    const declared = bound.get(fn.name);
    if (!declared) {
      findings.push(`${binding.name}: ${fn.name} is exported by graph-lite.h but not bound`);
      continue;
    }
    if (shape(declared) !== shape(fn)) {
      findings.push(
        `${binding.name}: ${fn.name} is bound as ${shape(declared)}, the header says ${shape(fn)}`,
      );
    }
    if (!binding.callSite(fn.name).test(code)) {
      findings.push(`${binding.name}: ${fn.name} is declared but the wrapper never calls it`);
    }
  }
  for (const name of bound.keys()) {
    if (!exported.has(name)) {
      findings.push(`${binding.name}: ${name} is bound but graph-lite.h does not export it`);
    }
  }
  return findings;
}

/** Reads one binding from disk and compares it with the header. */
export async function audit(
  repoRoot: string,
  binding: Binding,
  abi: AbiFunction[],
): Promise<string[]> {
  const root = `${repoRoot}/${binding.root}`;
  const bound = binding.parse(await Bun.file(`${root}/${binding.abiFile}`).text());
  let usage = '';
  for (const file of new Glob(binding.sources).scanSync({ cwd: root })) {
    if (file !== binding.abiFile) usage += `${await Bun.file(`${root}/${file}`).text()}\n`;
  }
  return compare(binding, abi, bound, usage);
}
