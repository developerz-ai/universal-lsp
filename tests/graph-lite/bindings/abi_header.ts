/**
 * Reads the exported entry points out of graph-lite's public C headers.
 *
 * Every declaration behind GRAPH_LITE_API becomes a name plus the width class
 * of its return value and of each parameter. A class is what a foreign-function
 * interface has to get right: a pointer, or an integer or float of one width.
 */
import { Glob } from 'bun';

export type AbiClass = 'ptr' | 'i32' | 'u16' | 'u32' | 'u64' | 'i64' | 'f64' | 'usize' | 'void';

export interface AbiFunction {
  name: string;
  returns: AbiClass;
  params: AbiClass[];
  /** The parameters as the header spells them, e.g. `const char* key`. */
  cParams: string[];
  cReturns: string;
}

const SCALARS = new Map<string, AbiClass>([
  ['void', 'void'],
  ['int', 'i32'],
  ['graph_lite_status', 'i32'],
  ['graph_lite_kind', 'i32'],
  ['graph_lite_value_kind', 'i32'],
  ['graph_lite_cursor_kind', 'i32'],
  ['graph_lite_walk_order', 'i32'],
  ['graph_lite_walk_direction', 'i32'],
  ['uint16_t', 'u16'],
  ['uint32_t', 'u32'],
  ['uint64_t', 'u64'],
  ['graph_lite_id', 'u64'],
  ['graph_lite_tag', 'u64'],
  ['int64_t', 'i64'],
  ['double', 'f64'],
  ['size_t', 'usize'],
]);

/** `const graph_lite_graph* g` -> ptr; `uint64_t cap` -> u64; `void` -> void. */
export function classify(cType: string): AbiClass {
  if (cType.includes('*')) return 'ptr';
  const base = cType.replace(/\bconst\b/g, '').trim();
  const known = SCALARS.get(base);
  if (!known) {
    throw new Error(
      `abi_header.ts: C type '${cType}' has no width class. Add it to SCALARS, ` +
        'then bind it in every binding.',
    );
  }
  return known;
}

/** Drops the parameter name: `graph_lite_id* out_id` -> `graph_lite_id*`. */
function typeOf(param: string): string {
  const text = param.replace(/\s+/g, ' ').trim();
  if (text === 'void') return text;
  return text.replace(/\s*\b\w+$/, '').trim();
}

export function parseDeclarations(source: string): AbiFunction[] {
  // Comments and preprocessor lines mention GRAPH_LITE_API without declaring anything.
  const withoutComments = source.replace(/\/\*[\s\S]*?\*\//g, '').replace(/^\s*#.*$/gm, '');
  const functions: AbiFunction[] = [];
  for (const match of withoutComments.matchAll(/\bGRAPH_LITE_API\b([^;{]+);/g)) {
    const declaration = (match[1] ?? '').replace(/\s+/g, ' ').trim();
    const shape = /^(.*?)\b(graph_lite_\w+)\s*\((.*)\)$/.exec(declaration);
    if (!shape) throw new Error(`abi_header.ts: cannot read the declaration '${declaration}'`);
    const [, cReturns = '', name = '', list = ''] = shape;
    const cParams = list.trim() === 'void' ? [] : list.split(',').map((p) => p.trim());
    functions.push({
      name,
      returns: classify(cReturns.trim()),
      params: cParams.map((p) => classify(typeOf(p))),
      cParams,
      cReturns: cReturns.trim(),
    });
  }
  return functions;
}

/**
 * Every entry point the public headers export: the umbrella `graph-lite.h`
 * itself, then the area headers it includes, each in header order.
 */
export async function readAbi(includeDir: string): Promise<AbiFunction[]> {
  const functions: AbiFunction[] = [];
  const files = [
    ...new Glob('graph-lite.h').scanSync({ cwd: includeDir }),
    ...[...new Glob('graph-lite/*.h').scanSync({ cwd: includeDir })].sort(),
  ];
  if (files.length === 0) throw new Error(`abi_header.ts: no public header under ${includeDir}`);
  for (const file of files) {
    functions.push(...parseDeclarations(await Bun.file(`${includeDir}/${file}`).text()));
  }
  return functions;
}
