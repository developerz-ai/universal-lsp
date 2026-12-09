import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from './lib/git.ts';

/**
 * The truncation sweep is split so ctest can run its parts in parallel, and the
 * split must satisfy two invariants at once: each part fits the 10 s per-test
 * budget, and the parts still cover every prefix of the golden file. A split
 * that drifts on either side fails silently: over budget, the build job goes
 * red at the end of a long run; under coverage, it reports green over prefixes
 * it never checked.
 */
const source = await Bun.file(`${REPO_ROOT}/tests/graph-lite/persistence_test.cpp`).text();

const SHARD_DECLARATION = /constexpr size_t kTruncationShards = (\d+);/;
const INSTANTIATION =
  /INSTANTIATE_TEST_SUITE_P\(Shards, TruncationSweep, ::testing::Range\(size_t\{0\}, kTruncationShards\)\);/;
const SWEEP_STRIDE = /length \+= kTruncationShards/;
const SWEEP_START = /length = GetParam\(\); length < golden\.size\(\)/;

describe('truncation sweep shards', () => {
  it('keeps every shard inside the 10 s per-test budget', () => {
    const match = SHARD_DECLARATION.exec(source);
    expect(match, 'kTruncationShards declaration is missing').not.toBeNull();
    const shards = Number((match as RegExpExecArray)[1]);
    expect(
      shards,
      `kTruncationShards=${shards} is below 16: at 8 shards CI run 48259041610 measured ` +
        '10.20s / 10.74s for a shard against the 10s per-test budget. Keep at least ' +
        '16 so a shard fits the budget.',
    ).toBeGreaterThanOrEqual(16);
  });

  it('still sweeps every golden-file prefix, interleaved by the same constant', () => {
    expect(source).toMatch(SHARD_DECLARATION);
    expect(source).toMatch(INSTANTIATION);
    expect(source).toMatch(SWEEP_START);
    expect(source).toMatch(SWEEP_STRIDE);
  });
});
