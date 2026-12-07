import { Cache, Store } from "./store";
import { makeAnything, makeRepo } from "./repo";

function pick(cache: Cache): Cache {
  return cache;
}

export function main(flag: boolean): void {
  // A factory imported from another file: its declared return type types `repo`
  const repo = makeRepo();
  repo.save("a");
  // A chain through an imported factory's method: Store's `get` in fact, but
  // members of a type from another file are not typed yet: candidates.
  repo.find("a").get("k");

  // A local factory with an annotated return
  pick(new Cache()).put("k");

  // A local whose type is inferred through an alias
  const store = new Store();
  const alias = store;
  alias.put("k");

  // Unknown stays unknown: no annotation, a conditional, so candidates only
  const maybe = makeAnything();
  maybe.save("b");

  // Reassigned to another class: Tier 3 sees a conflict (unknown). Tier 2's
  // lexical hint (`either = new Store()`) still gives a `heuristic` edge to
  // Store.get: a known gap, pinned by the golden.
  let either = new Store();
  either = new Cache();
  either.get("k");

  // A parameter typed by its annotation
  const viaParam = (s: Store) => s.get("k");
  viaParam(store);
}
