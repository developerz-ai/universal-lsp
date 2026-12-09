import { Shelf } from "./shelf";
import { makeRepo } from "./repo";

// Members of types from other files: each receiver's type is a path the
// resolver follows across files (Shelf.top returns Store, Shelf.cache is a
// Cache, makeRepo returns Repo whose find returns Store). One function per
// case, so each edge (caller -> callee) pins one receiver's resolution.
export function topPut(shelf: Shelf): void {
  shelf.top().put("k");
}

export function cachePut(shelf: Shelf): void {
  shelf.cache.put("k");
}

export function factoryPut(): void {
  makeRepo().find("b").put("k");
}

export function keptPut(shelf: Shelf): void {
  const kept = shelf.top();
  kept.put("k");
}

// A method's value, not its result: no type, candidates only.
export function methodValuePut(shelf: Shelf): void {
  shelf.top.call(shelf).put("k");
}
