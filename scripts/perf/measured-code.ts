/**
 * What a micro kernel really ran, read from callgrind's own output, held against the paths that
 * scripts/perf/micro.ts lists for it. The list decides which pull requests measure the kernel: a
 * path it lacks is a regression that no gate sees.
 */
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

/** `ulsp::analysis::types::RuleIndex::RuleIndex` of a demangled name: no arguments, no templates. */
export function qualifiedName(demangled: string): string {
  let name = demangled.replaceAll('(anonymous namespace)', 'anonymous');
  for (let before = ''; before !== name; ) {
    before = name;
    name = name.replace(/<[^<>]*>/g, '');
  }
  return name.split('(')[0]?.split(' ').at(-1) ?? '';
}

/**
 * Code under the measured frame that none of `sources` covers: a function that ran, and the .cpp
 * files that can define it. They are looked for in the directory its namespace names
 * (`ulsp::analysis::types`: analysis/src/types/). So one of `ulsp::analysis` itself is not seen,
 * nor one that a header defines, and a file that only calls a free function counts as one that can.
 */
export function unlistedCode(callgrind: string, sources: string[], root: string): string[] {
  const texts = new Map<string, { file: string; text: string }[]>();
  const compiledFrom = (dir: string) => {
    let read = texts.get(dir);
    if (!read) {
      const names = existsSync(join(root, dir)) ? readdirSync(join(root, dir)).sort() : [];
      read = names
        .filter((name) => name.endsWith('.cpp'))
        .map((name) => ({ file: dir + name, text: readFileSync(join(root, dir, name), 'utf8') }));
      texts.set(dir, read);
    }
    return read;
  };
  const found = new Map<string, string>();
  for (const [, demangled = ''] of callgrind.matchAll(/^c?fn=\(\d+\) (.+)$/gm)) {
    const name = qualifiedName(demangled);
    const [, analysis, space] = /^ulsp::(analysis::)?(\w+)::/.exec(name) ?? [];
    if (!space) continue;
    const [owner = '', called = ''] = name.split('::').slice(-2);
    // Types are the names with a capital here, and a member is defined as `Type::member(`.
    const defined = /^[A-Z]/.test(owner) ? `${owner}::${called}(` : `${called}(`;
    const files = compiledFrom(`${analysis ? 'analysis' : 'engine'}/src/${space}/`)
      .filter(({ text }) => text.includes(defined))
      .map(({ file }) => file);
    if (files.length === 0 || files.some((f) => sources.some((s) => f.startsWith(s)))) continue;
    const where = files.join(' or ');
    if (!found.has(where)) found.set(where, name);
  }
  return [...found].map(([where, name]) => `${name} (${where})`);
}
