import { describe, expect, it } from 'bun:test';

import { ccacheSummary, cmakeCacheValue, newerThanDb } from './doctor-probes.ts';

describe('ccacheSummary', () => {
  it('reports hit rate over cacheable compiles, and cache size against its limit', () => {
    const stats = [
      'cache_miss\t100',
      'cache_size_kibibyte\t1048576',
      'direct_cache_hit\t850',
      'max_cache_size_kibibyte\t5242880',
      'preprocessed_cache_hit\t50',
      'stats_zeroed_timestamp\t0',
    ].join('\n');
    expect(ccacheSummary(stats)).toBe('90.0% hits (900/1000), cache 1.00 GiB of 5.00 GiB');
  });

  it('does not divide by zero on a fresh cache', () => {
    expect(ccacheSummary('cache_miss\t0\ncache_size_kibibyte\t0\n')).toBe(
      'no compiles yet (0/0), cache 0.00 GiB',
    );
  });

  it('returns null for output that is not counters — an old ccache, an error message', () => {
    expect(ccacheSummary('ccache: unknown option --print-stats\n')).toBeNull();
  });
});

describe('cmakeCacheValue', () => {
  const cache =
    '// comment\nULSP_LINKER:INTERNAL=mold\nCMAKE_BUILD_TYPE:STRING=Debug\nX:STRING=a=b\n';

  it('reads a value by key, whatever its type', () => {
    expect(cmakeCacheValue(cache, 'ULSP_LINKER')).toBe('mold');
    expect(cmakeCacheValue(cache, 'CMAKE_BUILD_TYPE')).toBe('Debug');
  });

  it('keeps an = inside the value', () => {
    expect(cmakeCacheValue(cache, 'X')).toBe('a=b');
  });

  it('returns null for an absent key, and does not match a key by prefix', () => {
    expect(cmakeCacheValue(cache, 'ULSP')).toBeNull();
    expect(cmakeCacheValue(cache, 'MISSING')).toBeNull();
  });
});

describe('newerThanDb', () => {
  it('is null when every input is older than the database', () => {
    expect(newerThanDb(100, [{ path: 'CMakeLists.txt', mtimeMs: 99 }])).toBeNull();
    expect(newerThanDb(100, [])).toBeNull();
  });

  it('names the newest input modified after the database', () => {
    expect(
      newerThanDb(100, [
        { path: 'CMakeLists.txt', mtimeMs: 150 },
        { path: 'cmake/BuildSpeed.cmake', mtimeMs: 200 },
        { path: 'CMakePresets.json', mtimeMs: 50 },
      ]),
    ).toEqual({ path: 'cmake/BuildSpeed.cmake', mtimeMs: 200 });
  });
});
