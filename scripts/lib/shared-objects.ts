/**
 * Which of the objects that several shards of a suite need each shard compiles, when a push has
 * most of them to compile again. Without this every shard compiled them all: 4,758 compiles of
 * 1,713 objects in five ASan jobs, and the longest took 15 minutes of a 17-minute run.
 *
 * A shard compiles its part first and hands it over (ci.yml, .github/actions/share-objects), then
 * what only it needs, and then takes the other parts, which are there by now. A part that does not
 * come, or lacks an object, costs time and nothing else: the build that follows compiles what the
 * compiler cache does not have. So this decides no more than who compiles first.
 *
 * Pure: every shard of a commit computes the same deal from the same tree.
 */

/** What one shard has to do. */
export interface Need {
  /** The objects its binaries are made from. */
  objects: ReadonlySet<string>;
  /** Of its tests. */
  seconds: number;
}

export interface Deal {
  /** The shared objects each shard compiles for all: every one of them once. */
  parts: string[][];
  /** The objects each shard alone needs. */
  own: string[][];
}

/**
 * Deals the objects that more than one shard needs, each to the shard with the least to do so
 * far, starting from its tests and its own objects at `objectSeconds` each. In the order of their
 * paths: what a push changed lies together, and goes round.
 */
export function dealShared(needs: readonly Need[], objectSeconds: number): Deal {
  const users = new Map<string, number>();
  for (const { objects } of needs)
    for (const object of objects) users.set(object, (users.get(object) ?? 0) + 1);
  const own = needs.map(({ objects }) =>
    [...objects].filter((object) => users.get(object) === 1).sort(),
  );
  const load = needs.map(({ seconds }, i) => seconds + (own[i]?.length ?? 0) * objectSeconds);
  const parts: string[][] = needs.map(() => []);
  const shared = [...users].filter(([, count]) => count > 1).map(([object]) => object);
  for (const object of shared.sort()) {
    const least = load.indexOf(Math.min(...load));
    parts[least]?.push(object);
    load[least] = (load[least] ?? 0) + objectSeconds;
  }
  return { parts, own };
}
