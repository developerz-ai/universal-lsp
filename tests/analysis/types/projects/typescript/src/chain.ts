import { Shelf } from "./shelf";
import { makeRepo } from "./repo";

// Members of types from other files: each receiver's type is a path the
// resolver follows across files (Shelf.top returns Store, Shelf.cache is a
// Cache, makeRepo returns Repo whose find returns Store).
export function chain(shelf: Shelf): void {
  shelf.top().put("k");
  shelf.cache.put("k");
  makeRepo().find("b").put("k");
  const kept = shelf.top();
  kept.put("k");
  // A method's value, not its result: no type, candidates only.
  shelf.top.call(shelf).put("k");
}
