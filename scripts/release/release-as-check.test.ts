import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from '../lib/git.ts';
import { CONFIG, type ReleaseConfig, staleReleaseAs, tagFor } from './release-as-check.ts';

const config: ReleaseConfig = {
  packages: {
    '.': { component: 'ulsp', 'include-component-in-tag': false, 'release-as': '0.1.0' },
    'graph-lite': { component: 'graph-lite', 'release-as': '0.2.0' },
  },
};

describe('release-as check', () => {
  it('spells each package tag the way release.yml triggers on it', async () => {
    expect(tagFor(config.packages['.'] ?? {}, '0.1.0')).toBe('v0.1.0');
    expect(tagFor(config.packages['graph-lite'] ?? {}, '0.2.0')).toBe('graph-lite-v0.2.0');

    // The real config produces exactly the two patterns the release workflow runs on.
    const real = (await Bun.file(`${REPO_ROOT}/${CONFIG}`).json()) as ReleaseConfig;
    const release = Bun.YAML.parse(
      await Bun.file(`${REPO_ROOT}/.github/workflows/release.yml`).text(),
    ) as { on: { push: { tags: string[] } } };
    const produced = Object.values(real.packages).map((pkg) => `${tagFor(pkg, '').slice(0, -1)}v*`);
    expect(produced.sort()).toEqual([...release.on.push.tags].sort());
  });

  it('passes while the pinned versions are still to be released', () => {
    expect(staleReleaseAs(config, [])).toEqual([]);
    expect(
      staleReleaseAs(config, ['v0.0.9', 'graph-lite-v0.1.0', 'graph-lite-v0.2.0-rc.1']),
    ).toEqual([]);
  });

  it('names the package, the tag and the fix once a pinned version is tagged', () => {
    const problems = staleReleaseAs(config, ['v0.1.0']);
    expect(problems).toHaveLength(1);
    expect(problems[0]).toContain(
      'package "." has "release-as": "0.1.0" but v0.1.0 is already tagged',
    );
    expect(problems[0]).toContain('delete that line');
    expect(staleReleaseAs(config, ['v0.1.0', 'graph-lite-v0.2.0'])).toHaveLength(2);
  });

  it('does not confuse one product with the other', () => {
    // graph-lite 0.2.0 is tagged; the engine pinning 0.2.0 later is a different tag.
    const later: ReleaseConfig = {
      packages: { '.': { ...config.packages['.'], 'release-as': '0.2.0' } },
    };
    expect(staleReleaseAs(later, ['graph-lite-v0.2.0'])).toEqual([]);
  });

  it('passes a config with no pin at all', () => {
    expect(staleReleaseAs({ packages: { '.': { component: 'ulsp' } } }, ['v0.1.0'])).toEqual([]);
  });
});
