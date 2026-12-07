/** A bounded worker pool: `xargs -P`, with the results kept. */

export class PoolJobsError extends Error {
  constructor(jobs: number) {
    super(`pool: jobs must be a positive integer, got ${jobs}. Fix: pass -j <n> with n >= 1.`);
    this.name = 'PoolJobsError';
  }
}

/**
 * Run `worker` over `items`, at most `jobs` at a time. Results come back in
 * input order whatever order the workers finish in. A worker that throws
 * rejects the pool; the workers already started run to completion.
 */
export function runPool<T, R>(
  items: readonly T[],
  jobs: number,
  worker: (item: T) => Promise<R>,
): Promise<R[]> {
  if (!Number.isInteger(jobs) || jobs < 1) throw new PoolJobsError(jobs);

  const results = new Array<R>(items.length);
  let next = 0;
  const lane = async () => {
    while (next < items.length) {
      const index = next;
      next += 1;
      results[index] = await worker(items[index] as T);
    }
  };
  const lanes = Array.from({ length: Math.min(jobs, items.length) }, lane);
  return Promise.all(lanes).then(() => results);
}
