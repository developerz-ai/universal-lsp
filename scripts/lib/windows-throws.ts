/**
 * The exceptions a Windows build would copy byte by byte: classes whose entry in the table of a
 * `throw` names no copy constructor. clang leaves it out for one thrown in a precompiled header
 * (cmake/windows_pch_exceptions.hpp puts each back), and nothing else tells: the build is green
 * and std::exception_ptr frees twice what such an exception owns.
 *
 * Read from the entry's own symbol, `_CT??_R0?A<class>@8<constructor><size>`. One without the
 * constructor is right for a class that is copied by its bytes; none of the C++ library's, of
 * ours or of graph-lite's is one. A class of a single file (an anonymous namespace, or local to
 * a function) is never in a header.
 */
import { Glob } from 'bun';

const ENTRY = Buffer.from('_CT??_R0?A');
const BARE = /^_CT\?\?_R0\?A[UV](\S+)@8\d+$/;
const ONE_FILE = /\?A0x|\?\d+\?\?/;

/** The classes of `object`, as mangled, that are thrown with no copy constructor. */
export function bareThrows(object: Buffer): string[] {
  const found = new Set<string>();
  for (let at = object.indexOf(ENTRY); at !== -1; at = object.indexOf(ENTRY, at + 1)) {
    const name = object.toString('latin1', at, object.indexOf(0, at));
    const type = BARE.exec(name)?.[1];
    if (type !== undefined && /@(?:std|ulsp|graph_lite)@@$/.test(type) && !ONE_FILE.test(type))
      found.add(type);
  }
  return [...found].sort();
}

/** What lld leaves of a link with link-time optimisation, in the directory of `/lldltocache`. */
export const LINKED_OBJECTS = 'llvmcache-*';

/** Throws when an object under `tree` has such a throw; returns how many it read. */
export async function expectWholeThrows(tree: string, objects = '**/*.obj'): Promise<number> {
  const where = new Map<string, string>();
  let read = 0;
  for (const path of new Glob(objects).scanSync({ cwd: tree })) {
    read++;
    const object = Buffer.from(await Bun.file(`${tree}/${path}`).arrayBuffer());
    for (const type of bareThrows(object)) if (!where.has(type)) where.set(type, path);
  }
  if (read === 0) throw new Error(`${tree}: no ${objects} to look at; build it first`);
  if (where.size > 0) {
    const types = [...where].map(([type, path]) => `  ${type} (${path})`).join('\n');
    throw new Error(
      `thrown with no copy constructor, so std::exception_ptr frees twice what it owns:\n${types}\n` +
        'Fix: name each in cmake/windows_pch_exceptions.hpp',
    );
  }
  return read;
}
