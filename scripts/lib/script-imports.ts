/** What a script loads, for the guards that hold a list of scripts complete. */
import { posix } from 'node:path';

/** The relative modules a TypeScript source loads, as the parser sees them. */
export const relativeImports = (source: string) =>
  new Bun.Transpiler({ loader: 'ts' })
    .scanImports(source.replace(/^#!.*/, ''))
    .map((entry) => entry.path)
    .filter((specifier) => specifier.startsWith('.'));

/** `entries` and every script they reach through relative imports, sorted. */
export async function importClosure(root: string, entries: string[]): Promise<string[]> {
  const seen = new Set<string>();
  const walk = async (path: string) => {
    if (seen.has(path)) return;
    seen.add(path);
    if (!path.endsWith('.ts')) return;
    for (const specifier of relativeImports(await Bun.file(`${root}/${path}`).text())) {
      await walk(posix.join(posix.dirname(path), specifier));
    }
  };
  for (const entry of entries) await walk(entry);
  return [...seen].sort();
}
