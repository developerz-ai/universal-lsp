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
  ['graph_lite_id', 'u64'],
  ['graph_lite_tag', 'u64'],
  ['i64', 'i64'],
  ['f64', 'f64'],
  ['usize', 'usize'],
]);

function rustType(text: string, where: string): AbiClass {
  const type = text.trim();
  if (type.startsWith('*')) return 'ptr';
  const known = RUST_SCALARS.get(type);
  if (!known) throw new Error(`${where}: Rust type '${type}' has no width class`);
  return known;
}

export function parseRust(text: string): Map<string, Bound> {
  const bound = new Map<string, Bound>();
  const declaration = /\bpub fn (graph_lite_\w+)\s*\(([^)]*)\)\s*(?:->\s*([^;]+))?;/g;
  for (const [, name = '', params = '', returns] of text.matchAll(declaration)) {
    bound.set(name, {
      returns: returns === undefined ? 'void' : rustType(returns, name),
      params: list(params).map((param) => rustType(param.slice(param.indexOf(':') + 1), name)),
    });
  }
  return bound;
}

export const BINDINGS: Binding[] = [
  {
    name: 'python',
    root: 'bindings/python',
    abiFile: 'graph_lite/_abi.py',
    sources: 'graph_lite/**/*.py',
    parse: table(/"(?<name>graph_lite_\w+)":\s*\(\s*(?<returns>\w+),\s*\[(?<params>[^\]]*)\]/g),
  },
  {
    name: 'ruby',
    root: 'bindings/ruby',
    abiFile: 'lib/graph_lite/abi.rb',
    sources: 'lib/**/*.rb',
    parse: table(/\b(?<name>graph_lite_\w+):\s*\[\s*(?<returns>\w+),\s*\[(?<params>[^\]]*)\]/g),
  },
  {
    name: 'javascript',
    root: 'bindings/javascript',
    abiFile: 'src/abi.ts',
    sources: 'src/**/*.ts',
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
  },
];

function shape(bound: Bound): string {
  return `(${bound.params.join(', ')}) -> ${bound.returns}`;
}

/**
 * Everything wrong with one binding, one line each; empty when it matches.
 * `usage` is the wrapper's source text, where every entry point must be called.
 */
export function compare(
  binding: string,
  abi: AbiFunction[],
  bound: Map<string, Bound>,
  usage: string,
): string[] {
  const findings: string[] = [];
  const exported = new Set(abi.map((fn) => fn.name));
  for (const fn of abi) {
    const declared = bound.get(fn.name);
    if (!declared) {
      findings.push(`${binding}: ${fn.name} is exported by graph-lite.h but not bound`);
      continue;
    }
    if (shape(declared) !== shape(fn)) {
      findings.push(
        `${binding}: ${fn.name} is bound as ${shape(declared)}, the header says ${shape(fn)}`,
      );
    }
    if (!new RegExp(`\\b${fn.name}\\b`).test(usage)) {
      findings.push(`${binding}: ${fn.name} is declared but the wrapper never calls it`);
    }
  }
  for (const name of bound.keys()) {
    if (!exported.has(name)) {
      findings.push(`${binding}: ${name} is bound but graph-lite.h does not export it`);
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
    if (file !== binding.abiFile) usage += await Bun.file(`${root}/${file}`).text();
  }
  return compare(binding.name, abi, bound, usage);
}
