import { beforeEach, describe, expect, it } from 'bun:test';

import { changesOf } from '../lib/changelog.ts';
import { fakeGh } from '../lib/gh-fake.ts';
import { EXIT } from '../lib/pr-checks.ts';
import { ReleaseWorld, released, SLUG, TOKEN } from '../lib/release-world.ts';
import { main } from './main.ts';

const next = released['.'].replace(/\.(\d+)\.\d+$/, (_, minor) => `.${Number(minor) + 1}.0`);
const TAG = `v${next}`;
const TITLE = `chore(main): release ${next}`;
const RUNS = ['rust-truth.yml', 'deep.yml', 'release.yml', 'micro.yml', 'perf.yml'];
const ALL = RUNS.map((workflow) => `${workflow} ${TAG}`);

let world: ReleaseWorld;
/** What was started at `tag`, in its order. */
const startedAt = (tag: string) => world.runs.filter((run) => run.endsWith(` ${tag}`));
beforeEach(() => {
  world = new ReleaseWorld();
});

/** bin/release on `world`: its exit code, and what it printed. */
async function release(...argv: string[]) {
  const fake = fakeGh(world.gh);
  const git = async () => `${world.local ?? world.main}\n`;
  const code = await main(argv, { ...fake.deps, fetch: world.fetch, git });
  const said = [...fake.out, ...fake.err].join('\n');
  expect(said).not.toContain(TOKEN);
  expect(fake.calls.flat()).not.toContain(TOKEN);
  return { code, said };
}

/** The release PR as `bin/release pr` opens it, merged. */
async function merged() {
  expect((await release('pr')).code).toBe(EXIT.ok);
  const pull = world.pulls.at(-1) as (typeof world.pulls)[number];
  const at = world.merge(pull);
  world.writes = [];
  return { pull, at };
}

describe('bin/release pr', () => {
  it("opens the release PR as whoever runs it, with release-please's title, label and files", async () => {
    const { code, said } = await release('pr');
    expect({ code, said }).toMatchObject({ code: EXIT.ok });
    const open = world.pulls.filter(({ state }) => state === 'open');
    expect(open.map(({ title, user }) => [title, user.login])).toEqual([[TITLE, 'maria']]);
    expect(open[0]?.labels).toEqual([{ name: 'autorelease: pending' }]);
    expect(open[0]?.body).toContain('it opens an index in half the time');
    const at = world.branches[open[0]?.head.ref as string] as string;
    const written = world.trees[at] ?? {};
    expect(Object.keys(written).sort()).toEqual([
      '.release-please-manifest.json',
      'CHANGELOG.md',
      changesOf(next),
      'engine/include/engine/version.h',
    ]);
    expect(written['CHANGELOG.md']).toContain(`\n\n- [${next}](${changesOf(next)}) (20`);
    expect(written['CHANGELOG.md']).not.toContain('it opens an index');
    expect(written[changesOf(next)]).toMatch(/^## \[/);
    expect(written[changesOf(next)]).toContain('* it opens an index in half the time');
    expect(written['engine/include/engine/version.h']).toContain(
      `#define ULSP_VERSION_STRING "${next}"`,
    );
    expect(said).toContain(`as maria`);
  });

  it('writes the open one anew', async () => {
    await release('pr');
    world.push('fix: it ends where the file does', ['engine/src/a.cpp']);
    const { code, said } = await release('pr');
    expect(code).toBe(EXIT.ok);
    expect(said).toContain(`refresh #102: ${TITLE}`);
    expect(world.pulls).toHaveLength(3);
    expect(world.pulls[2]?.body).toContain('it ends where the file does');
  });

  it('goes on where the PR was opened and not labelled', async () => {
    world.down = ['POST issues/'];
    expect((await release('pr')).code).toBe(EXIT.failed);
    expect(world.pulls[2]?.labels).toEqual([]);
    world.down = [];
    expect((await release('pr')).code).toBe(EXIT.ok);
    expect(world.pulls).toHaveLength(3);
    expect(world.pulls[2]?.labels).toEqual([{ name: 'autorelease: pending' }]);
  });

  it('says what it would do in a dry run, the text of the PR too, and writes nothing', async () => {
    const { code, said } = await release('pr', '--dry-run');
    expect(code).toBe(EXIT.ok);
    expect(said).toContain(`open: ${TITLE}`);
    expect(said).toContain('it opens an index in half the time');
    expect(world.writes).toEqual([]);
  });

  it('refuses the bot, another main, a PR of the bot and a merged one without its tag', async () => {
    const refused = async (why: string) => {
      const { code, said } = await release('pr');
      expect({ code, writes: world.writes }).toEqual({ code: EXIT.refused, writes: [] });
      expect(said).toContain(why);
    };
    world.viewer = 'github-actions[bot]';
    await refused("this is github-actions[bot], and a release is somebody's");
    world.viewer = 'maria';
    world.local = 'c'.repeat(40);
    await refused('main is at ccccccccc in this checkout');
    world.local = undefined;
    const pull = world.pull('ulsp', TITLE, { user: { login: 'github-actions[bot]' } });
    await refused('Fix: gh pr close 102 --delete-branch');
    pull.state = 'closed';
    await release('pr');
    world.merge(world.pulls[3] as typeof pull);
    world.writes = [];
    await refused(`#103 is merged and has no ${TAG} yet. Fix: bin/release tag, first`);
  });

  it('says so where nothing is to be released', async () => {
    world.commits.shift();
    expect(await release('pr')).toMatchObject({ code: EXIT.ok });
    expect(world.writes).toEqual([]);
  });
});

describe('bin/release tag', () => {
  /** All that a release has once the command is through, and nothing of it twice. */
  function done(at: string, label = ['autorelease: tagged']) {
    expect(world.tags[TAG]).toBe(at);
    const made = world.releases.filter(({ tag_name }) => tag_name === TAG);
    expect(made.map(({ draft, author }) => [draft, author.login])).toEqual([[true, 'maria']]);
    expect(startedAt(TAG)).toEqual(ALL);
    expect(world.pulls.at(-1)?.labels.map(({ name }) => name)).toEqual(label);
  }

  it('tags the merge, drafts the release and starts what runs there, in that order', async () => {
    const { at } = await merged();
    expect(await release('tag')).toMatchObject({ code: EXIT.ok });
    done(at);
    expect(world.writes.slice(0, 2)).toEqual(['POST git/refs', 'POST releases']);
    expect(world.writes.slice(-5)).toEqual(ALL.map((run) => `run ${run}`));
    expect(world.releases[0]?.body).toContain('it opens an index in half the time');
    // Again: nothing is left.
    world.writes = [];
    expect(await release('tag')).toMatchObject({ code: EXIT.ok });
    expect(world.writes).toEqual([]);
  });

  it('goes on after each place where it can end', async () => {
    for (const down of [
      'POST git/refs', // merged, and no tag
      'POST releases', // the tag, and no draft
      'POST issues/102/comments', // the draft, and the label says that there is none
      'DELETE issues/',
      'POST issues/102/labels', // release-please has taken the old label off, and looks no more
    ]) {
      world = new ReleaseWorld();
      const { at } = await merged();
      world.down = [down];
      expect({ down, ...(await release('tag')) }).toMatchObject({ down, code: EXIT.failed });
      expect({ down, runs: startedAt(TAG) }).toEqual({ down, runs: [] });
      world.down = [];
      expect({ down, ...(await release('tag')) }).toMatchObject({ down, code: EXIT.ok });
      done(at, down.endsWith('labels') ? [] : undefined);
    }
  });

  it('starts the rest when one is refused, and only that one the next time', async () => {
    const { at } = await merged();
    world.down = [`run deep.yml ${TAG}`];
    const { code, said } = await release('tag');
    expect(code).toBe(EXIT.failed);
    expect(said).toContain(`deep.yml was not started at ${TAG}`);
    expect(startedAt(TAG)).toEqual(ALL.filter((run) => !run.startsWith('deep.yml')));
    world.down = [];
    world.writes = [];
    expect((await release('tag')).code).toBe(EXIT.ok);
    expect(world.writes).toEqual([`run deep.yml ${TAG}`]);
    world.runs = [...ALL];
    done(at);
  });

  it('starts a bench that GitHub refused though the release is public by then, and it alone', async () => {
    await merged();
    world.down = [`run perf.yml ${TAG}`];
    expect((await release('tag')).code).toBe(EXIT.failed);
    world.down = [];
    (world.releases[0] as (typeof world.releases)[number]).draft = false;
    // And of the release before it GitHub has forgotten the runs.
    world.runs = startedAt(TAG);
    world.writes = [];
    expect((await release('tag', '--dry-run')).said).toContain(`start: perf.yml at ${TAG}`);
    const { code, said } = await release('tag');
    expect({ code, said }).toMatchObject({ code: EXIT.ok });
    expect(world.writes).toEqual([`run perf.yml ${TAG}`]);
    // And then there is nothing left to do.
    expect(await release('tag')).toMatchObject({ code: EXIT.refused });
    expect(world.writes).toHaveLength(1);
  });

  it('starts only its release for graph-lite', async () => {
    world.push('fix(graph-lite): a', ['graph-lite/src/a.cpp']);
    await release('pr');
    const pull = world.pulls.find(({ state, title }) => state === 'open' && /lite/.test(title));
    world.merge(pull as (typeof world.pulls)[number]);
    const before = world.runs.length;
    const { code, said } = await release('tag');
    expect(code).toBe(EXIT.ok);
    expect(world.runs.slice(before)).toEqual([expect.stringMatching(/^release\.yml graph-lite-v/)]);
    expect(said).toContain(`is not merged, so it gets no tag: ${TITLE}`);
  });

  it('says what it would do in a dry run, and writes nothing', async () => {
    await merged();
    const { code, said } = await release('tag', '--dry-run');
    expect(code).toBe(EXIT.ok);
    expect(said).toContain(`tag and draft: ${TAG}, from #102`);
    for (const run of RUNS) expect(said).toContain(`start: ${run} at ${TAG}`);
    expect(world.writes).toEqual([]);
  });

  it('refuses the bot, another main, a PR that is not merged, and a tag somewhere else', async () => {
    const refused = async (why: string) => {
      world.writes = [];
      const { code, said } = await release('tag');
      expect({ code, writes: world.writes }).toEqual({ code: EXIT.refused, writes: [] });
      expect(said).toContain(why);
    };
    await refused('no release PR is merged or open. Fix: bin/release pr');
    await release('pr');
    await refused(`#102 is not merged, so it gets no tag: ${TITLE}`);
    world.merge(world.pulls[2] as (typeof world.pulls)[number]);
    world.viewer = 'github-actions[bot]';
    await refused("this is github-actions[bot], and a release is somebody's");
    world.viewer = 'maria';
    world.local = 'c'.repeat(40);
    await refused('main is at ccccccccc in this checkout');
    world.local = undefined;
    world.tags[TAG] = 'd'.repeat(40);
    await refused(`${TAG} is at ddddddddd already`);
  });
});

describe('bin/release', () => {
  // Why `bin/pr merge` refuses such a release PR.
  it('has in no changelog what came between the writing of a release PR and its merge', async () => {
    await release('pr');
    world.push('feat: it came late', ['engine/src/a.cpp']);
    const pull = world.pulls[2] as (typeof world.pulls)[number];
    world.merge(pull);
    await release('tag');
    world.push('fix: it came after', ['engine/src/a.cpp']);
    await release('pr');
    expect(world.pulls[3]?.body).toContain('it came after');
    for (const { body } of world.pulls) expect(body).not.toContain('it came late');
  });

  it('prints no token, whatever the error quotes', async () => {
    const { fetch } = world;
    world.fetch = async (url, init) => {
      if (init?.method === 'POST' && url.endsWith('/releases')) throw new Error(`with ${TOKEN}`);
      return fetch(url, init);
    };
    await merged();
    const { code, said } = await release('tag');
    expect(code).toBe(EXIT.failed);
    expect(said).toContain('with ***');
    expect(said).toContain('What was written stays. `bin/release tag` again goes on from there.');
  });

  it('lets no request of a dry run write', async () => {
    const { GitHub } = await import('release-please');
    const { readOnly } = await import('./cut.ts');
    const [owner = '', repo = ''] = SLUG.split('/');
    const fetch = readOnly(world.fetch);
    const github = await GitHub.create({ owner, repo, token: TOKEN, defaultBranch: 'main', fetch });
    await expect(github.commentOnIssue('a', 100)).rejects.toThrow('a dry run was to write, POST');
    expect(world.writes).toEqual([]);
  });
});
