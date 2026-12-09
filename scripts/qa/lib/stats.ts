/** Small, pure numeric helpers for QA reports. No I/O: every function here is unit-tested. */

export class QaError extends Error {}

/** Nearest-rank percentile (p in 0..100) of a non-empty sample. */
export function percentile(values: number[], p: number): number {
  if (values.length === 0) throw new QaError('percentile of an empty sample');
  if (p < 0 || p > 100) throw new QaError(`percentile ${p} is outside 0..100`);
  const sorted = [...values].sort((a, b) => a - b);
  const rank = Math.max(1, Math.ceil((p / 100) * sorted.length));
  return sorted[rank - 1] as number;
}

export const median = (values: number[]) => percentile(values, 50);

/**
 * Least-squares slope of y over x. Used for RSS drift: x in minutes, y in MiB, so the
 * slope reads as MiB/min. Fewer than two points, or no spread in x, is no trend at all.
 */
export function slope(points: Array<[number, number]>): number {
  if (points.length < 2) return 0;
  const n = points.length;
  const mx = points.reduce((s, [x]) => s + x, 0) / n;
  const my = points.reduce((s, [, y]) => s + y, 0) / n;
  let num = 0;
  let den = 0;
  for (const [x, y] of points) {
    num += (x - mx) * (y - my);
    den += (x - mx) * (x - mx);
  }
  return den === 0 ? 0 : num / den;
}

/**
 * The lowest y of each `width`-wide window of x (windows start at multiples of
 * `width`), as [window start, min y], for the windows wholly inside [from, to]. A
 * long-lived process's memory is a resting level plus transients that come and go;
 * the floor follows the resting level, so its slope is drift, not the timing of the
 * last spike. A partial window at either end holds too few samples to have a floor:
 * one transient alone in it would weigh as much as a whole window of resting level.
 * Points need not be sorted.
 */
export function floors(
  points: Array<[number, number]>,
  width: number,
  from: number,
  to: number,
): Array<[number, number]> {
  if (!(width > 0)) throw new QaError(`floor window must be > 0, got ${width}`);
  const low = new Map<number, number>();
  for (const [x, y] of points) {
    const w = Math.floor(x / width);
    if (w * width < from || (w + 1) * width > to) continue;
    const seen = low.get(w);
    if (seen === undefined || y < seen) low.set(w, y);
  }
  return [...low.entries()].sort(([a], [b]) => a - b).map(([w, y]) => [w * width, y]);
}

/** |A ∩ B| / |A ∪ B|; two empty sets agree perfectly. */
export function jaccard<T>(a: Set<T>, b: Set<T>): number {
  if (a.size === 0 && b.size === 0) return 1;
  let inter = 0;
  for (const x of a) if (b.has(x)) inter++;
  return inter / (a.size + b.size - inter);
}

/** Elements of `a` missing from `b`, sorted for stable reports. */
export function only<T>(a: Set<T>, b: Set<T>): T[] {
  return [...a].filter((x) => !b.has(x)).sort();
}

/** Deterministic 32-bit FNV-1a — seeds sampling so two runs pick the same symbols. */
export function fnv1a(text: string): number {
  let h = 0x811c9dc5;
  for (let i = 0; i < text.length; i++) {
    h ^= text.charCodeAt(i);
    h = Math.imul(h, 0x01000193) >>> 0;
  }
  return h;
}
