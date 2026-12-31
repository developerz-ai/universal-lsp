import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { REPO_ROOT } from './lib/git.ts';
import { scratchDir } from './lib/scratch.ts';
import { holds } from './lib/workflow-if.ts';

/**
 * How a release is cut, end to end, asserted because it runs unattended and a
 * mistake in it is permanent: conventional PR titles → the release PR
 * (release-please.yml) → a tag and a DRAFT release → release.yml fills the draft
 * and publishes it. Each hand-off below is a place the chain has broken for
 * someone: a tag that triggers nothing, a release visible before its binaries, a
 * prerelease that took "latest".
 */
interface Step {
  id?: string;
  if?: string;
  name?: string;
  uses?: string;
  run?: string;
  env?: Record<string, string>;
  with?: Record<string, string>;
}
interface Job {
  permissions?: Record<string, string>;
  steps: Step[];
}
interface Workflow {
  on: Record<string, { branches?: string[]; tags?: string[]; types?: string[] }>;
  permissions?: Record<string, string>;
  jobs: Record<string, Job>;
}
interface Section {
  type: string;
  section: string;
  hidden?: boolean;
}
interface ReleaseConfig {
  'release-type': string;
  'separate-pull-requests': boolean;
  'bump-minor-pre-major': boolean;
  draft: boolean;
  'force-tag-creation': boolean;
  'always-update': boolean;
  'changelog-sections': Section[];
  packages: Record<string, { 'exclude-paths'?: string[]; 'release-as'?: string }>;
}

const read = (path: string) => Bun.file(`${REPO_ROOT}/${path}`).text();
const workflow = async (file: string) =>
  Bun.YAML.parse(await read(`.github/workflows/${file}`)) as Workflow;

const config = (await Bun.file(`${REPO_ROOT}/release-please-config.json`).json()) as ReleaseConfig;
const releasePlease = await workflow('release-please.yml');
const prTitle = await workflow('pr-title.yml');
const release = await workflow('release.yml');

// Runs the workflow's own shell, several times a test: past 5 s on a loaded machine.
setDefaultTimeout(60_000);

describe('release PR workflow', () => {
  const { check, dispatch } = releasePlease.jobs as Record<string, Job>;
  const job = releasePlease.jobs['release-please'] as Job;

  it('runs on main only; write scopes only on the jobs that use them', () => {
    expect(releasePlease.on).toEqual({ push: { branches: ['main'] } });
    expect(releasePlease.permissions).toEqual({ contents: 'read' });
    expect(check?.permissions).toBeUndefined();
    expect(job.permissions).toEqual({
      contents: 'write',
      'pull-requests': 'write',
      issues: 'write',
    });
    expect(dispatch?.permissions).toEqual({ actions: 'write' });
  });

  it('acts with GITHUB_TOKEN: no stored credential, nothing to expire', async () => {
    expect(job.steps).toHaveLength(1);
    expect(job.steps[0]?.uses).toStartWith('googleapis/release-please-action@');
    expect(job.steps[0]?.with).toEqual({
      token: '$' + '{{ github.token }}',
      'config-file': 'release-please-config.json',
      'manifest-file': '.release-please-manifest.json',
    });
    expect(await read('.github/workflows/release-please.yml')).not.toContain('secrets.');
  });

  /** What the job starts at these tags, where GitHub refuses each of `refused`, and how it ends. */
  async function dispatched(tags: { ulsp?: string; graphLite?: string }, ...refused: string[]) {
    using scratch = scratchDir('ulsp-dispatch-');
    const { dir } = scratch;
    writeFileSync(
      join(dir, 'gh'),
      `#!/bin/sh\necho "$*" >> '${dir}/calls'\ncase "$3" in ${[...refused, 'none'].join('|')}) exit 1 ;; esac\n`,
    );
    chmodSync(join(dir, 'gh'), 0o755);
    let red = false;
    let said = '';
    for (const { run = 'exit 99', if: when } of dispatch?.steps ?? []) {
      const context = { env: { ULSP_TAG: tags.ulsp ?? '' } };
      if ((red && !when?.includes('cancelled()')) || !holds(when, context)) continue;
      const shell = Bun.spawn(['bash', '-e', '-c', run], {
        env: {
          PATH: `${dir}:${process.env.PATH}`,
          ULSP_TAG: tags.ulsp ?? '',
          GRAPH_LITE_TAG: tags.graphLite ?? '',
        },
        stdout: 'pipe',
      });
      said += await new Response(shell.stdout).text();
      red ||= (await shell.exited) !== 0;
    }
    const calls = readFileSync(join(dir, 'calls'), 'utf8').trim().split('\n');
    const errors = said.split('\n').filter((line) => line.startsWith('::error::'));
    return { red, errors, started: calls.map((call) => call.replace(/^workflow run /, '')) };
  }

  it('starts what GITHUB_TOKEN cannot: release.yml at each tag, and what it waits for', async () => {
    // A tag made by GITHUB_TOKEN fires no workflow; a dispatch is the documented
    // exception. Without these the tag never becomes a release.
    expect(dispatch?.steps.every((s) => s.uses === undefined)).toBe(true);
    const graphLite = 'release.yml --ref graph-lite-v0.3.0 -f tag=graph-lite-v0.3.0';
    // No ci.yml: a dispatched run never attaches to the release PR, whose `Aggregate CI` is
    // that of its own pull_request run, approved below.
    expect(await dispatched({ ulsp: 'v1.2.3', graphLite: 'graph-lite-v0.3.0' })).toEqual({
      red: false,
      errors: [],
      started: [
        'rust-truth.yml --ref v1.2.3',
        'deep.yml --ref v1.2.3',
        'release.yml --ref v1.2.3 -f tag=v1.2.3',
        graphLite,
        'micro.yml --ref v1.2.3',
        'perf.yml --ref v1.2.3',
      ],
    });
    const library = await dispatched({ graphLite: 'graph-lite-v0.3.0' });
    expect(library).toEqual({ red: false, errors: [], started: [graphLite] });
    const needs = (j: Job | undefined) => (j as { needs?: string } | undefined)?.needs;
    expect(needs(dispatch)).toBe('release-please');
  });

  it('starts the rest when one is refused, says how to start that one, and is red', async () => {
    const tags = { ulsp: 'v1.2.3', graphLite: 'graph-lite-v0.3.0' };
    const all = (await dispatched(tags)).started;
    for (const refused of ['deep.yml', 'micro.yml']) {
      const done = await dispatched(tags, refused);
      expect(done).toMatchObject({ red: true, started: all });
      expect(done.errors).toHaveLength(1);
      expect(done.errors[0]).toContain(`by hand: gh workflow run ${refused} --ref v1.2.3`);
    }
    const none = await dispatched(tags, 'release.yml');
    expect(none.errors.map((line) => line.split('by hand: ')[1])).toEqual(
      ['v1.2.3', 'graph-lite-v0.3.0'].map(
        (tag) => `gh workflow run release.yml --ref ${tag} -f tag=${tag}`,
      ),
    );
  });

  it('dispatch targets exist: each accepts workflow_dispatch', async () => {
    const started = ['release.yml', 'micro.yml', 'perf.yml'];
    for (const file of [...started, 'rust-truth.yml', 'deep.yml']) {
      expect(Object.keys((await workflow(file)).on)).toContain('workflow_dispatch');
    }
  });

  it('refuses a stale release-as pin before opening a PR from it, without a write token', () => {
    expect(check?.steps.some((s) => s.run?.includes('scripts/release/release-as-check.ts'))).toBe(
      true,
    );
    expect((job as { needs?: string }).needs).toBe('check');
  });
});

describe('release-please config', () => {
  it('refreshes every open release PR on each push', () => {
    // Both PRs edit neighbouring manifest lines, so merging one conflicts the
    // other. Without this, release-please leaves a PR whose notes did not change
    // as it was, and the second release cannot be merged.
    expect(config['always-update']).toBe(true);
  });

  it('opens a draft with its tag, one PR per product', () => {
    // draft: the release is invisible until release.yml has attached every asset.
    // force-tag-creation: GitHub creates a draft's tag only on publish, and
    // release.yml is dispatched at that tag.
    expect(config.draft).toBe(true);
    expect(config['force-tag-creation']).toBe(true);
    expect(config['separate-pull-requests']).toBe(true);
    expect(config['release-type']).toBe('simple');
  });

  it('never reaches 1.0.0 by accident: before it, a breaking change bumps the minor', () => {
    expect(config['bump-minor-pre-major']).toBe(true);
  });

  it("keeps graph-lite's commits out of the engine's changelog", () => {
    expect(config.packages['.']?.['exclude-paths']).toContain('graph-lite');
    expect(Object.keys(config.packages).sort()).toEqual(['.', 'graph-lite']);
  });

  it('shows features, fixes, performance, reverts and docs; hides the rest', () => {
    const shown = config['changelog-sections'].filter((s) => !s.hidden).map((s) => s.type);
    expect(shown).toEqual(['feat', 'fix', 'perf', 'revert', 'docs']);
  });
});

describe('PR title workflow', () => {
  const job = prTitle.jobs.conventional as Job;
  const lint = job.steps[0] as Step;

  it('checks out nothing: it only reads the title', () => {
    expect(Object.keys(prTitle.on)).toEqual(['pull_request']);
    expect(job.steps).toHaveLength(1);
    expect(lint.uses).toStartWith('amannn/action-semantic-pull-request@');
    expect(lint.run).toBeUndefined();
    expect(prTitle.permissions).toEqual({});
    expect(job.permissions).toEqual({ 'pull-requests': 'read' });
  });

  it('re-checks when the title is edited', () => {
    expect(prTitle.on.pull_request?.types).toContain('edited');
  });

  it('accepts exactly the types the changelog knows', () => {
    // A type the title check accepts and the config does not list falls into no
    // section; one the config lists and the check refuses can never be merged.
    const accepted = (lint.with?.types ?? '').split('\n').filter((t) => t !== '');
    expect(accepted.sort()).toEqual(config['changelog-sections'].map((s) => s.type).sort());
  });
});

describe('publishing', () => {
  const publish = release.jobs.publish as Job;
  const step = publish.steps.find((s) => s.name === 'Fill the draft and publish it') as Step;

  /**
   * Runs the publish step, whose SHA256SUMS is `x`, against a fake `gh`; returns its exit code
   * and every `gh` call. `there`: the SHA256SUMS of the release on GitHub, if it has one.
   */
  async function run(tag: string, view: 'draft' | 'published' | 'missing', there?: string) {
    const dir = scratchDir('ulsp-publish-').dir;
    const log = join(dir, 'gh.log');
    const viewed = { draft: 'echo true', published: 'echo false', missing: 'exit 1' }[view];
    writeFileSync(
      join(dir, 'gh'),
      `#!/bin/sh
echo "$*" >> "${log}"
case "$2" in
  view) ${viewed} ;;
  download) for out; do :; done; ${there === undefined ? 'exit 1' : `printf %s '${there}' > "$out"`} ;;
esac
`,
    );
    chmodSync(join(dir, 'gh'), 0o755);
    await Bun.write(join(dir, 'dist/SHA256SUMS'), 'x');
    await Bun.write(join(dir, 'notes/release-notes.md'), 'x');
    const code = await Bun.spawn(['bash', '-c', step.run ?? 'exit 99'], {
      cwd: dir,
      env: { PATH: `${dir}:${process.env.PATH}`, REF_NAME: tag, REPO: 'o/r' },
      stdout: 'ignore',
      stderr: 'ignore',
    }).exited;
    let calls: string[] = [];
    try {
      calls = readFileSync(log, 'utf8').trim().split('\n');
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
    return { code, calls, edit: calls.find((c) => c.startsWith('release edit')) ?? '' };
  }

  it('attaches the assets to the draft, then publishes it with the rendered notes', async () => {
    const { code, calls, edit } = await run('v1.2.3', 'draft');
    expect(code).toBe(0);
    expect(calls.map((c) => c.split(' ').slice(0, 2).join(' '))).toEqual([
      'release view',
      'release upload',
      'release edit',
    ]);
    expect(calls[1]).toContain('dist/SHA256SUMS');
    expect(edit).toContain('--notes-file notes/release-notes.md');
    expect(edit).toContain('--draft=false');
    expect(edit).toContain('--title Universal LSP v1.2.3');
    // Nothing creates a release here: release-please opened it.
    expect(step.run).not.toContain('gh release create');
    expect(step.run).not.toContain('--generate-notes');
  });

  it('a stable engine release takes "latest"; a prerelease and graph-lite never do', async () => {
    // `releases/latest/download/install.sh` must always mean the newest stable engine.
    expect((await run('v1.2.3', 'draft')).edit).toEndWith('--draft=false --latest');
    for (const tag of ['v1.2.3-rc.1', 'v1.2.3-beta.2', 'v2.0.0-alpha']) {
      expect((await run(tag, 'draft')).edit).toEndWith('--draft=false --prerelease --latest=false');
    }
    const graphLite = (await run('graph-lite-v0.2.0', 'draft')).edit;
    expect(graphLite).toEndWith('--draft=false --latest=false');
    expect(graphLite).toContain('--title graph-lite v0.2.0');
  });

  const DOWNLOAD = 'release download v1.2.3 --repo o/r --pattern SHA256SUMS --output public.sums';

  it('never touches a release that is already published', async () => {
    for (const there of ['y', undefined]) {
      const { code, calls } = await run('v1.2.3', 'published', there);
      expect(code).toBe(1);
      expect(calls.slice(1)).toEqual([DOWNLOAD]);
    }
    expect(step.run).toContain('a published version is never overwritten');
  });

  // `gh release edit --draft=false` can take effect and lose its answer. That run is red, and
  // npm and the image wait for the re-run, which finds the release public.
  it('is done when the public release holds the very assets of this run', async () => {
    const { code, calls } = await run('v1.2.3', 'published', 'x');
    expect(code).toBe(0);
    expect(calls.slice(1)).toEqual([DOWNLOAD]);
  });

  it('refuses a tag pushed by hand: there is no draft to fill', async () => {
    const { code, calls } = await run('v1.2.3', 'missing');
    expect(code).toBe(1);
    expect(calls).toHaveLength(1);
    expect(step.run).toContain('a release is cut by merging its release PR');
  });

  it('renders the notes in a job without the write token, from the signed checksums', () => {
    const notes = release.jobs.notes as Job;
    expect(notes.permissions).toBeUndefined();
    expect(notes.steps.map((s) => s.run ?? '').join('\n')).toContain(
      'bun run scripts/release/notes.ts --tag "$REF_NAME" --sums signed/SHA256SUMS',
    );
    expect(notes.steps.find((s) => s.with?.name === 'dist-signed')).toBeDefined();
    // And the token-holding job runs nothing from the tree.
    expect(publish.steps.some((s) => s.uses?.startsWith('actions/checkout@'))).toBe(false);
    expect(publish.steps.map((s) => s.run ?? '').join('\n')).not.toMatch(/\bbunx?\s|scripts\//);
  });

  it('checks every tag, engine or graph-lite, against the version in the tree', () => {
    const check = (release.jobs.tag as Job).steps.find((s) =>
      s.run?.includes('scripts/release/version-check.ts --tag "$REF_NAME"'),
    ) as Step & { if?: string };
    expect(check).toBeDefined();
    expect(check.if).toBeUndefined();
  });
});

describe('.github/release.yml (GitHub-generated notes)', () => {
  it('groups by the labels the repo uses, and leaves the release PRs out', async () => {
    const generated = Bun.YAML.parse(await read('.github/release.yml')) as {
      changelog: {
        exclude: { labels: string[] };
        categories: { title: string; labels: string[] }[];
      };
    };
    expect(generated.changelog.categories.map((c) => c.labels[0])).toEqual([
      'type:feat',
      'type:fix',
      'type:perf',
      'type:docs',
      'dependencies',
      '*',
    ]);
    expect(generated.changelog.exclude.labels).toContain('autorelease: tagged');
  });
});
