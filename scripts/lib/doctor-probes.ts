/** The parsing behind `bin/dev doctor` rows, apart from the script so it can be tested. */

/**
 * `ccache --print-stats` (tab-separated counters) → the two numbers that say
 * whether the cache is earning its keep. `null` when the output has no counters.
 */
export function ccacheSummary(printStats: string): string | null {
  const stat = new Map<string, number>();
  for (const line of printStats.split('\n')) {
    const [key, value] = line.split('\t');
    if (key && value !== undefined) stat.set(key, Number(value));
  }
  const miss = stat.get('cache_miss');
  const sizeKib = stat.get('cache_size_kibibyte');
  if (miss === undefined || sizeKib === undefined) return null;

  const hit = (stat.get('direct_cache_hit') ?? 0) + (stat.get('preprocessed_cache_hit') ?? 0);
  const calls = hit + miss;
  const rate = calls === 0 ? 'no compiles yet' : `${((100 * hit) / calls).toFixed(1)}% hits`;
  const gib = (kib: number) => `${(kib / 1024 / 1024).toFixed(2)} GiB`;
  const max = stat.get('max_cache_size_kibibyte');
  return `${rate} (${hit}/${calls}), cache ${gib(sizeKib)}${max ? ` of ${gib(max)}` : ''}`;
}

/** One entry's value from a CMakeCache.txt (`KEY:TYPE=value`), or `null`. */
export function cmakeCacheValue(cache: string, key: string): string | null {
  for (const line of cache.split('\n')) {
    if (!line.startsWith(`${key}:`)) continue;
    const eq = line.indexOf('=');
    if (eq !== -1) return line.slice(eq + 1);
  }
  return null;
}

export interface Stamp {
  path: string;
  mtimeMs: number;
}

/**
 * The newest build-definition file modified after the compile database was
 * written, or `null` when the database is fresh. clangd reading a stale database
 * reports "file not found" for a header the build itself resolves.
 */
export function newerThanDb(dbMtimeMs: number, inputs: Stamp[]): Stamp | null {
  let newest: Stamp | null = null;
  for (const input of inputs) {
    if (input.mtimeMs > dbMtimeMs && input.mtimeMs > (newest?.mtimeMs ?? 0)) newest = input;
  }
  return newest;
}
