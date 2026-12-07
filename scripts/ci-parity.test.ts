import { describe, expect, it } from 'bun:test';

import { GATE_STEPS, stepCommand } from './lib/gate.ts';
import { REPO_ROOT } from './lib/git.ts';
import { PINNED_CLANG_FORMAT, PINNED_CLANG_TIDY } from './lib/prereqs.ts';

/**
 * Drift between the local gate and CI is invisible until it costs a day, so
 * assert it. A check that exists only in CI makes agents push red repeatedly and
 * blame the flake; a check that exists only locally means CI is not a gate.
 */
const ci = await Bun.file(`${REPO_ROOT}/.github/workflows/ci.yml`).text();
const release = await Bun.file(`${REPO_ROOT}/.github/workflows/release.yml`).text();

interface Step {
  id?: string;
  name?: string;
  uses?: string;
  if?: string;
  run?: string;
  env?: Record<string, string>;
  with?: Record<string, unknown>;
}
interface Job {
  steps: Step[];
  strategy?: { matrix: Record<string, unknown> };
}
interface Workflow {
  jobs: Record<string, Job>;
}
const jobsOf = (yaml: string) => (Bun.YAML.parse(yaml) as Workflow).jobs;
const stepsOf = (yaml: string) => Object.values(jobsOf(yaml)).flatMap((job) => job.steps);
const ciJobs = jobsOf(ci);
const ciSteps = stepsOf(ci);
const allSteps = [...ciSteps, ...stepsOf(release)];

describe('CI parity', () => {
  it('CI runs every command bin/check runs', () => {
    const missing = GATE_STEPS.filter((s) => !ci.includes(stepCommand(s))).map(stepCommand);
    expect(missing).toEqual([]);
  });

  it('CI pins runners deliberately', () => {
    // Changing where CI runs means changing this assertion in the same commit,
    // with a human deciding. A "temporary" runner switch nobody reverses is how
    // a repo's required check goes absent rather than red.
    const runners = [...ci.matchAll(/runs-on:\s*(\S+)/g)].map((m) => m[1]);
    expect(runners.length).toBeGreaterThan(0);
    expect([...new Set(runners)]).toEqual(['ubuntu-latest']);
  });

  it('every CI job carries a timeout — a hung job holds the merge and teaches nothing', () => {
    // Scan the jobs block only: `on:` also has two-space keys, and counting
    // those made this assertion pass or fail for the wrong reason.
    const jobsBlock = ci.slice(ci.indexOf('\njobs:\n'));
    const jobs = [...jobsBlock.matchAll(/^ {2}([a-z][a-z0-9-]*):$/gm)].map((m) => m[1]);
    const timeouts = [...jobsBlock.matchAll(/^ {4}timeout-minutes:/gm)];

    expect(jobs.length).toBeGreaterThan(0);
    expect(timeouts.length).toBe(jobs.length);
  });

  it('the aggregate job needs every other job, so a new job cannot be forgotten', () => {
    const jobsBlock = ci.slice(ci.indexOf('\njobs:\n'));
    const jobs = [...jobsBlock.matchAll(/^ {2}([a-z][a-z0-9-]*):$/gm)].map((m) => m[1]);
    const aggregate = jobsBlock.match(/^ {4}needs: \[([^\]]+)\]/m)?.[1] ?? '';
    const needed = aggregate.split(',').map((s) => s.trim());

    // Every job except the aggregate itself must be in its needs list.
    expect(jobs.filter((j) => j !== 'ci' && !needed.includes(j))).toEqual([]);
  });

  it('caches are restored on every run and saved only by a push to main', () => {
    // A PR that saves fills the cache quota with entries no other branch can read,
    // and evicts the main entries every branch restores from.
    // The combined action saves in its post step, on every event — never use it.
    expect(ciSteps.filter((s) => s.uses?.startsWith('actions/cache@'))).toEqual([]);

    const saves = ciSteps.filter((s) => s.uses?.startsWith('actions/cache/save@'));
    expect(saves.length).toBeGreaterThan(0);
    for (const save of saves) {
      // BOTH, joined by &&: `push || main` would let a manual run on main save.
      expect(save.if).toStartWith(
        "github.event_name == 'push' && github.ref == 'refs/heads/main' && ",
      );
      expect(save.if).not.toContain('||');
    }

    const restored = ciSteps
      .filter((s) => s.uses?.startsWith('actions/cache/restore@'))
      .map((s) => s.with?.path);
    expect(saves.map((s) => s.with?.path).filter((path) => !restored.includes(path))).toEqual([]);
  });

  it('a ccache archive is saved only when the build added something to it', () => {
    // The key carries the SHA, so without this every push to main uploads three
    // archives identical to the ones it restored.
    const saves = ciSteps.filter(
      (s) => s.uses?.startsWith('actions/cache/save@') && s.with?.path === '.cache/ccache',
    );
    expect(saves.length).toBeGreaterThan(0);
    for (const save of saves) {
      expect(save.if).toEndWith(" && steps.ccache-stats.outputs.misses != '0'");
    }
    // The counters come back with the restored archive: unless they are zeroed
    // first, "misses" counts every earlier run and is never 0.
    // And zeroed BEFORE the build: after it, the reset erases the very misses
    // that decide the save. So the order is asserted per job, not the count.
    const ccache = (s: Step, action: string) =>
      s.uses?.startsWith(`actions/cache/${action}@`) && s.with?.path === '.cache/ccache';
    const jobs = Object.values(ciJobs).filter((job) => job.steps.some((s) => ccache(s, 'save')));
    expect(jobs.length).toBe(saves.length);
    for (const { steps } of jobs) {
      const order = [
        steps.findIndex((s) => ccache(s, 'restore')),
        steps.findIndex((s) => s.run === 'ccache --zero-stats'),
        steps.findIndex((s) => s.name === 'Build'),
        steps.findIndex((s) => s.id === 'ccache-stats'),
        steps.findIndex((s) => ccache(s, 'save')),
      ];
      expect(order).not.toContain(-1);
      expect(order).toEqual([...order].sort((a, b) => a - b));
    }
  });

  it('the aggregate job fails closed when detect did not succeed', async () => {
    // Every build lane is gated on detect's output. A detect that is skipped
    // leaves them skipped too: no "failure" to find, and a green required check.
    const grade = ciJobs.ci?.steps.find((s) => s.name === 'Grade the run');
    expect(grade?.env?.DETECT_RESULT).toBe('$' + '{{ needs.detect.result }}');
    expect(grade?.env?.NEEDS).toBe('$' + '{{ toJSON(needs) }}');

    // Run the grading script itself: asserting on its text passes just as well
    // when the branch it guards says `exit 0`.
    const exitCode = (detect: string, results: Record<string, string>) => {
      const needs = Object.fromEntries(
        Object.entries({ detect, ...results }).map(([job, result]) => [job, { result }]),
      );
      return Bun.spawn(['bash', '-c', grade?.run ?? 'exit 99'], {
        env: {
          PATH: process.env.PATH,
          DETECT_RESULT: detect,
          NEEDS: JSON.stringify(needs, null, 2),
        },
        stdout: 'ignore',
        stderr: 'ignore',
      }).exited;
    };
    const green = { guards: 'success', build: 'success', sanitizers: 'success' };

    expect(await exitCode('success', green)).toBe(0);
    // A docs-only change: detect succeeded and chose to skip the build lanes.
    expect(await exitCode('success', { guards: 'success', build: 'skipped' })).toBe(0);
    for (const detect of ['failure', 'skipped', 'cancelled']) {
      expect(await exitCode(detect, { guards: 'success', build: 'skipped' })).toBe(1);
    }
    expect(await exitCode('success', { ...green, build: 'failure' })).toBe(1);
    expect(await exitCode('success', { ...green, sanitizers: 'cancelled' })).toBe(1);
  });

  it('a PR builds with clang; the merge queue, main and a manual run add gcc', () => {
    // Anything that is not a pull_request gets both cells — the merge queue above
    // all: it is the last point a gcc-only break can be stopped before main.
    expect(ciJobs.build?.strategy?.matrix.compiler).toBe(
      '$' +
        `{{ fromJSON(github.event_name == 'pull_request' && '["clang"]' || '["clang", "gcc"]') }}`,
    );
  });

  it('every action is pinned to a commit SHA, in every workflow', () => {
    // A tag is mutable: `@v7` runs whatever that tag points at on the day.
    const unpinned = allSteps
      .map((s) => s.uses)
      .filter((u): u is string => u !== undefined && !/@[0-9a-f]{40}$/.test(u));
    expect(unpinned).toEqual([]);
  });

  it('clang-format and clang-tidy are installed and run by pinned major, in every workflow', () => {
    // Their verdicts change between releases: a new clang-tidy promotes a check
    // to an error, a new clang-format reflows. Unversioned, the runner image
    // decides what "clean" means and the gate goes red on an upgrade nobody made.
    const runs = allSteps.map((s) => s.run ?? '');
    for (const [tool, pinned] of [
      ['clang-format', PINNED_CLANG_FORMAT],
      ['clang-tidy', PINNED_CLANG_TIDY],
    ] as const) {
      // Every mention is the pinned binary — the one the local tooling names too.
      expect(runs.filter((run) => run.replaceAll(pinned, '').includes(tool))).toEqual([]);
    }

    // Each job that runs one installs it itself: another job's install is another runner's.
    const releaseJobs = jobsOf(release);
    for (const [job, pinned] of [
      [ciJobs.guards, PINNED_CLANG_FORMAT],
      [ciJobs.static, PINNED_CLANG_TIDY],
      [releaseJobs.verify, PINNED_CLANG_FORMAT],
    ] as const) {
      const install = new RegExp(`apt-get install .*${pinned}\\b`);
      expect(job?.steps.some((s) => install.test(s.run ?? ''))).toBe(true);
    }

    // And runs it: an install beside a deleted, commented-out or `if: false`
    // command pins nothing. So only the lines of unconditional steps count.
    const commands = (job?: Job) =>
      (job?.steps ?? [])
        .filter((s) => s.if === undefined)
        .flatMap((s) => (s.run ?? '').split('\n').map((line) => line.trim()));
    expect(commands(ciJobs.static).some((c) => c.startsWith(`${PINNED_CLANG_TIDY} -p `))).toBe(
      true,
    );
    const format = ciJobs.guards?.steps.find((s) => s.run === 'bun run scripts/format.ts --check');
    expect(format?.env?.CLANG_FORMAT).toBe(PINNED_CLANG_FORMAT);
    expect(format?.if).toBeUndefined();
    expect(commands(releaseJobs.verify)).toContain('bin/check');
  });

  it('no checkout leaves the token in the git config', () => {
    const checkouts = allSteps.filter((s) => s.uses?.startsWith('actions/checkout@'));
    expect(checkouts.length).toBeGreaterThan(0);
    expect(checkouts.filter((s) => s.with?.['persist-credentials'] !== false)).toEqual([]);
  });

  it('CI also runs for the merge queue and on demand', () => {
    const triggers = ci.slice(ci.indexOf('\non:\n'), ci.indexOf('\npermissions:\n'));
    for (const trigger of ['pull_request', 'push', 'merge_group', 'workflow_dispatch']) {
      expect(triggers).toMatch(new RegExp(`^ {2}${trigger}:`, 'm'));
    }
  });
});

/**
 * The release and image workflows run rarely and unattended, with the widest
 * tokens in the repo. Their shape is asserted here because nobody is watching
 * when they run: a drifted permission or an unpinned action is found by an
 * attacker or by a failed release, never by a reviewer.
 */
interface Job {
  name?: string;
  'runs-on': string;
  'timeout-minutes'?: number;
  permissions?: Record<string, string>;
  concurrency?: { group: string; 'cancel-in-progress': boolean };
  strategy?: { matrix?: { include?: Array<Record<string, string>> } };
  steps: Array<{ uses?: string; run?: string }>;
}
interface Workflow {
  name: string;
  on: Record<string, { workflows?: string[] }>;
  permissions?: Record<string, string>;
  jobs: Record<string, Job>;
}

const WORKFLOWS = ['ci.yml', 'release.yml', 'images.yml'] as const;
type WorkflowFile = (typeof WORKFLOWS)[number];

const text = {} as Record<WorkflowFile, string>;
const parsed = {} as Record<WorkflowFile, Workflow>;
for (const file of WORKFLOWS) {
  text[file] = await Bun.file(`${REPO_ROOT}/.github/workflows/${file}`).text();
  parsed[file] = Bun.YAML.parse(text[file]) as Workflow;
}
const jobsOf = (file: WorkflowFile) => Object.entries(parsed[file].jobs);

/** Runner labels a workflow can land on: literal `runs-on` plus every matrix `runner`. */
function runnerLabels(file: WorkflowFile): string[] {
  const labels = new Set<string>();
  for (const [, job] of jobsOf(file)) {
    if (!job['runs-on'].includes('matrix.runner')) labels.add(job['runs-on']);
    else for (const cell of job.strategy?.matrix?.include ?? []) labels.add(cell.runner as string);
  }
  return [...labels].sort();
}

/** Ids of the jobs granted `scope: write`. */
const jobsWith = (file: WorkflowFile, scope: string) =>
  jobsOf(file)
    .filter(([, job]) => job.permissions?.[scope] === 'write')
    .map(([id]) => id);

describe('release + image workflows', () => {
  it('every action in every workflow is pinned to a full commit SHA, with its version beside it', () => {
    // A tag is a pointer its owner can move; a SHA is the code that was reviewed.
    const unpinned: string[] = [];
    for (const file of WORKFLOWS) {
      for (const line of text[file].split('\n')) {
        if (!/^\s*(?:- )?uses:/.test(line)) continue;
        if (!/uses: [\w.-]+\/[\w./-]+@[0-9a-f]{40} # v\d/.test(line)) {
          unpinned.push(`${file}: ${line.trim()}`);
        }
      }
    }
    expect(unpinned).toEqual([]);
  });

  it('every release and image job carries a timeout', () => {
    for (const file of ['release.yml', 'images.yml'] as const) {
      const missing = jobsOf(file)
        .filter(([, job]) => typeof job['timeout-minutes'] !== 'number')
        .map(([id]) => `${file}:${id}`);
      expect(missing).toEqual([]);
    }
  });

  it('runs on exactly the runners decided here', () => {
    // macOS and Windows are the most expensive minutes there are: tag-only, in
    // release.yml, and nowhere else. A label nothing serves leaves a job queued
    // forever, so adding one is a decision made in this file.
    expect(runnerLabels('release.yml')).toEqual([
      'macos-15',
      'macos-15-intel',
      'ubuntu-24.04-arm',
      'ubuntu-latest',
      'windows-2025',
    ]);
    expect(runnerLabels('images.yml')).toEqual(['ubuntu-24.04-arm', 'ubuntu-latest']);
    expect(Object.keys(parsed['release.yml'].on)).toEqual(['push']);
  });

  it('grants nothing at workflow level and write scopes only to the jobs that use them', () => {
    for (const file of ['release.yml', 'images.yml'] as const) {
      expect(parsed[file].permissions).toEqual({ contents: 'read' });
    }
    expect(jobsWith('release.yml', 'contents')).toEqual(['publish']);
    expect(jobsWith('release.yml', 'id-token')).toEqual(['sign']);
    expect(jobsWith('release.yml', 'attestations')).toEqual(['sign']);
    expect(jobsWith('release.yml', 'packages')).toEqual([]);

    expect(jobsWith('images.yml', 'packages')).toEqual(['ci-image', 'build', 'publish', 'promote']);
    for (const scope of ['contents', 'id-token', 'attestations']) {
      expect(jobsWith('images.yml', scope)).toEqual([]);
    }
  });

  it('a job holding an OIDC token runs no code from the tree and restores no cache', () => {
    // A poisoned cache or a script from the checkout would run with the signing
    // identity. The signing job's only inputs are this run's own artifacts.
    const allowed = [
      'actions/download-artifact',
      'actions/upload-artifact',
      'actions/attest-build-provenance',
      'sigstore/cosign-installer',
    ];
    const offenders: string[] = [];
    for (const file of ['release.yml', 'images.yml'] as const) {
      for (const [id, job] of jobsOf(file)) {
        if (job.permissions?.['id-token'] !== 'write') continue;
        for (const step of job.steps) {
          const action = step.uses?.split('@')[0];
          if (action && !allowed.includes(action)) offenders.push(`${file}:${id} uses ${action}`);
          if (/\bbunx?\s|(?:^|\s)(?:bin|scripts|docker)\//m.test(step.run ?? '')) {
            offenders.push(`${file}:${id} runs a script from the tree`);
          }
        }
      }
    }
    expect(offenders).toEqual([]);
  });

  it('builds every target the packager knows, and refuses to sign fewer', async () => {
    const { TARGETS } = await import('./release/package.ts');
    const jobs = parsed['release.yml'].jobs;
    const built = [jobs.linux, jobs.native]
      .flatMap((job) => job?.strategy?.matrix?.include ?? [])
      .map((cell) => cell.target as string);
    expect(built.sort()).toEqual([...TARGETS].sort());
    const presence = jobs.sign?.steps.find((step) => step.run?.includes('for target in'))?.run;
    expect(presence).toContain(`for target in ${TARGETS.join(' ')};`);
  });

  it('promotes latest in its own serialized job, on the verdict of the real aggregate', () => {
    const promote = parsed['images.yml'].jobs.promote as Job;
    expect(promote.concurrency).toEqual({
      group: 'promote-ulsp-latest',
      'cancel-in-progress': false,
    });
    // The promotion reads ci.yml's aggregate job by NAME, and wakes on the CI
    // workflow by NAME. Renaming either silently stops `latest` from moving.
    const script = promote.steps.map((step) => step.run ?? '').join('\n');
    expect(script).toContain(`select(.name == "${parsed['ci.yml'].jobs.ci?.name}")`);
    expect(script).toContain('actions/workflows/ci.yml/runs');
    expect(parsed['images.yml'].on.workflow_run?.workflows).toEqual([parsed['ci.yml'].name]);
    // Smoke-tested before the channel moves.
    expect(script).toContain('docker/smoke.sh');
    expect(script.indexOf('docker/smoke.sh')).toBeLessThan(script.indexOf(':latest'));
  });

  it('every image is smoke-tested before it is pushed', () => {
    const steps = (parsed['images.yml'].jobs.build as Job).steps.map((step) => step.run ?? '');
    const smoke = steps.findIndex((run) => run.includes('docker/smoke.sh'));
    const push = steps.findIndex((run) => run.includes('docker push'));
    expect(smoke).toBeGreaterThan(-1);
    expect(push).toBeGreaterThan(smoke);
  });
});

describe('Dockerfiles', () => {
  it('pin every base image by digest', async () => {
    // A tag is rebuilt under you; the digest is the bytes that were tested.
    for (const file of ['docker/release.Dockerfile', 'docker/ci.Dockerfile']) {
      const lines = (await Bun.file(`${REPO_ROOT}/${file}`).text()).split('\n');
      const stages = new Set<string>(['scratch']);
      const from = lines.filter((line) => /^FROM\s/.test(line));
      expect(from.length).toBeGreaterThan(0);
      for (const line of from) {
        const [, image = '', , alias] = line.split(/\s+/);
        if (!stages.has(image)) expect(`${file}: ${image}`).toMatch(/@sha256:[0-9a-f]{64}$/);
        if (alias) stages.add(alias);
      }
    }
  });

  it('the toolchain image installs the bun version the repo pins', async () => {
    const pinned = (await Bun.file(`${REPO_ROOT}/.bun-version`).text()).trim();
    const dockerfile = await Bun.file(`${REPO_ROOT}/docker/ci.Dockerfile`).text();
    expect(dockerfile.match(/^ARG BUN_VERSION=(\S+)$/m)?.[1]).toBe(pinned);
  });

  it('the release image is scratch and starts the MCP server in runner mode', async () => {
    const lines = (await Bun.file(`${REPO_ROOT}/docker/release.Dockerfile`).text()).split('\n');
    expect(lines).toContain('ENTRYPOINT ["/ulsp", "serve", "--mcp", "--no-daemon"]');
    expect(lines.filter((line) => /^FROM\s/.test(line)).at(-1)).toBe('FROM scratch');
  });
});
