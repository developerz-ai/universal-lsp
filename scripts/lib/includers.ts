/**
 * Who includes a header, by the text of the `#include` lines. A guess: a name can be another
 * file's too, and an `#if` can leave the line out. Who acts on it asks the compiler what it read.
 */
import { posix } from 'node:path';

const INCLUDE = /^[ \t]*#[ \t]*include[ \t]*["<]([^">]+)[">]/gm;

/** For each of `files` (repo-relative) that another one includes, those that do. */
export function includersOf(
  files: readonly string[],
  text: (file: string) => string,
): Map<string, Set<string>> {
  const known = new Set(files);
  const named = Map.groupBy(files, (file) => posix.basename(file));
  const includers = new Map<string, Set<string>>();
  for (const file of files) {
    for (const [, name = ''] of text(file).matchAll(INCLUDE)) {
      const beside = posix.join(posix.dirname(file), name);
      const meant = known.has(beside)
        ? [beside]
        : (named.get(posix.basename(name)) ?? []).filter((path) => path.endsWith(`/${name}`));
      for (const path of meant) includers.set(path, (includers.get(path) ?? new Set()).add(file));
    }
  }
  return includers;
}

/** The files that reach `header`, by how many includes away they are: the direct ones first. */
export function reachedFrom(header: string, includers: Map<string, Set<string>>): string[][] {
  const seen = new Set([header]);
  const rings: string[][] = [];
  for (let ring = [header]; ring.length > 0; ) {
    ring = [...new Set(ring.flatMap((file) => [...(includers.get(file) ?? [])]))].filter(
      (file) => !seen.has(file),
    );
    for (const file of ring) seen.add(file);
    if (ring.length > 0) rings.push(ring.sort());
  }
  return rings;
}
