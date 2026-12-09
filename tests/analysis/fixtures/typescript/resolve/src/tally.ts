// `counts` is a Map: its get() is the standard library's, never Store.get.
export function tally(words: string[]): number {
  const counts = new Map<string, number>();
  for (const w of words) {
    counts.set(w, (counts.get(w) ?? 0) + 1);
  }
  return counts.size;
}
