import { describe, expect, it } from 'bun:test';
import { chmodSync } from 'node:fs';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { scratchDir } from './lib/scratch.ts';

/**
 * The release and image workflows run rarely and unattended, with the widest
 * tokens in the repo. Their shape is asserted here because nobody is watching
 * when they run: a drifted permission or an unpinned action is found by an
 * attacker or by a failed release, never by a reviewer.
 */
interface Job {
  name?: string;
  /** A whole workflow in this job's place: then it has no runner and no step of its own. */
  uses?: string;
  'runs-on': string;
  'timeout-minutes'?: number;
  permissions?: Record<string, string>;
  concurrency?: { group: string; 'cancel-in-progress': boolean };
  strategy?: { matrix?: { include?: Array<Record<string, string>> } };
  needs?: string | string[];
  if?: string;
  env?: Record<string, string>;
  steps: Step[];
}
interface Step {
  id?: string;
  name?: string;
  if?: string;
  uses?: string;
  run?: string;
  with?: Record<string, string>;
  env?: Record<string, string>;
}
interface Workflow {
  name: string;
  on: Record<string, { workflows?: string[] }>;
  permissions?: Record<string, string>;
  jobs: Record<string, Job>;
}

const WORKFLOWS = ['ci.yml', 'release.yml', 'release-build.yml', 'images.yml'] as const;
type WorkflowFile = (typeof WORKFLOWS)[number];

const text = {} as Record<WorkflowFile, string>;
const parsed = {} as Record<WorkflowFile, Workflow>;
for (const file of WORKFLOWS) {
  text[file] = await Bun.file(`${REPO_ROOT}/.github/workflows/${file}`).text();
  parsed[file] = Bun.YAML.parse(text[file]) as Workflow;
  for (const job of Object.values(parsed[file].jobs)) job.steps ??= [];
}
/** What runs with a release's rights or makes its files. */
const RELEASE = ['release.yml', 'release-build.yml', 'images.yml'] as const;
const jobsOf = (file: WorkflowFile) => Object.entries(parsed[file].jobs);

/** Every workflow file, discovered: a new one is held to the pin rule without being listed. */
const everyWorkflow: Record<string, string> = {};
for (const file of new Bun.Glob('*.yml').scanSync(`${REPO_ROOT}/.github/workflows`)) {
  everyWorkflow[file] = await Bun.file(`${REPO_ROOT}/.github/workflows/${file}`).text();
}

/** Runner labels a workflow can land on: literal `runs-on` plus every matrix `runner`. */
function runnerLabels(file: WorkflowFile): string[] {
  const labels = new Set<string>();
  for (const [, job] of jobsOf(file)) {
    if (job.uses) continue;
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
    for (const [file, body] of Object.entries(everyWorkflow)) {
      for (const line of body.split('\n')) {
        // A workflow of this repository is the same commit's: there is nothing to pin.
        if (!/^\s*(?:- )?uses: (?!\.\/\.github\/)/.test(line)) continue;
        if (!/uses: [\w.-]+\/[\w./-]+@[0-9a-f]{40} # v\d/.test(line)) {
          unpinned.push(`${file}: ${line.trim()}`);
        }
      }
    }
    expect(unpinned).toEqual([]);
  });

  // GitHub refuses to start such a run on a public repository: the check shows as
  // failed on every PR and has tested nothing.
  it('no workflow is triggered by pull_request_target', async () => {
    // `on` may be one event, a list or a mapping.
    const events = (on: unknown) =>
      typeof on === 'string' ? [on] : Array.isArray(on) ? on : Object.keys(on ?? {});
    for (const on of ['x', ['x'], { x: null }]) expect(events(on)).toEqual(['x']);

    const triggered: string[] = [];
    const files = new Bun.Glob('.github/workflows/*.{yml,yaml}');
    for await (const file of files.scan({ cwd: REPO_ROOT, dot: true })) {
      const { on } = Bun.YAML.parse(await Bun.file(`${REPO_ROOT}/${file}`).text()) as Workflow;
      if (events(on).includes('pull_request_target')) triggered.push(file);
    }
    expect(triggered).toEqual([]);
  });

  it('every release and image job carries a timeout', () => {
    for (const file of RELEASE) {
      const missing = jobsOf(file)
        .filter(([, job]) => !job.uses && typeof job['timeout-minutes'] !== 'number')
        .map(([id]) => `${file}:${id}`);
      expect(missing).toEqual([]);
    }
  });

  it('runs on exactly the runners decided here', () => {
    // macOS and Windows are the most expensive minutes there are: the release, its
    // rehearsal and ci.yml's portability cells (held by ci-parity.test.ts), nowhere else.
    // A label nothing serves leaves a job queued forever, so adding one is a decision
    // made in this file.
    expect(runnerLabels('release.yml')).toEqual(['macos-15', 'ubuntu-latest']);
    expect(runnerLabels('release-build.yml')).toEqual([
      'macos-15',
      'macos-15-intel',
      'ubuntu-24.04-arm',
      'ubuntu-latest',
      'windows-2025',
    ]);
    expect(runnerLabels('images.yml')).toEqual(['ubuntu-latest']);
    expect(Object.keys(parsed['release.yml'].on)).toEqual(['workflow_dispatch']);
  });

  it('grants nothing at workflow level and write scopes only to the jobs that use them', () => {
    for (const file of RELEASE) {
      expect(parsed[file].permissions).toEqual({ contents: 'read' });
    }
    expect(jobsOf('release-build.yml').filter(([, job]) => job.permissions)).toEqual([]);
    expect(jobsWith('release.yml', 'contents')).toEqual(['publish']);
    // sign: cosign + attestations. npm: trusted publishing, and it runs no code from the tree.
    expect(jobsWith('release.yml', 'id-token')).toEqual(['sign', 'npm']);
    expect(jobsWith('release.yml', 'attestations')).toEqual(['sign']);
    expect(jobsWith('release.yml', 'packages')).toEqual(['image']);

    expect(jobsWith('images.yml', 'packages')).toEqual(['ci-image']);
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
      // npm's trusted publishing needs Node >= 22.14; the step restores no cache.
      'actions/setup-node',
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
    const { linux, native } = parsed['release-build.yml'].jobs;
    const built = [linux, native]
      .flatMap((job) => job?.strategy?.matrix?.include ?? [])
      .map((cell) => cell.target as string);
    expect(built.sort()).toEqual([...TARGETS].sort());
    const presence = parsed['release.yml'].jobs.sign?.steps.find((step) =>
      step.run?.includes('for target in'),
    )?.run;
    expect(presence).toContain(`for target in ${TARGETS.join(' ')};`);
  });

  it("runs the engine's suite on macOS before anything is signed", () => {
    // No other lane is sure to: ci.yml's macOS cell runs it only for a diff that names code
    // macOS runs differently, and the darwin builds above compile no test.
    const { macos, build, sign } = parsed['release.yml'].jobs;
    const { native } = parsed['release-build.yml'].jobs;
    const arm = native?.strategy?.matrix?.include?.find((cell) => cell.target === 'darwin-arm64');
    expect(macos?.['runs-on']).toBe(arm?.runner as string);
    expect(macos?.if).toBe(build?.if as string);
    expect(macos?.steps.at(-1)?.run).toContain(
      'bun run scripts/release/native-build.ts --macos-dev',
    );
    expect(macos?.steps.filter((step) => 'if' in step)).toEqual([]);
    expect([sign?.needs].flat()).toContain('macos');
  });

  it('builds nothing before the Rust ground truth passed at an engine tag', async () => {
    const { RUST_TRUTH_CHECK } = await import('./release/ci-passed.ts');
    const { jobs } = Bun.YAML.parse(everyWorkflow['rust-truth.yml'] ?? '') as Workflow;
    expect(Object.values(jobs).map((job) => job.name)).toEqual([RUST_TRUTH_CHECK]);
    const wait = parsed['release.yml'].jobs.verify?.steps.at(-1);
    expect(wait?.run).toContain(`ci-passed.ts --sha "$SHA" --check '${RUST_TRUTH_CHECK}'`);
    expect(wait?.if).toBe("startsWith(github.ref_name, 'v')");
  });

  const release = parsed['release.yml'].jobs;
  const uploads = (job: Job) =>
    job.steps.some(
      (step) =>
        step.uses?.startsWith('actions/upload-artifact@') && step.with?.name?.startsWith('dist-'),
    );
  const needsOf = (job: Job | undefined) => [job?.needs ?? []].flat();

  it('sign waits for every job that uploads a release asset, and refuses to sign without one', () => {
    // An asset uploaded after `sign` ran is not in SHA256SUMS, so no installer can check it.
    const producers = Object.entries(release)
      .filter(([id, job]) => id !== 'sign' && (uploads(job) || job.uses))
      .map(([id]) => id);
    expect(producers).toEqual(['build', 'graph-lite']);
    expect(producers.filter((id) => !needsOf(release.sign).includes(id))).toEqual([]);
    const presence = release.sign?.steps.find((step) => step.run?.includes('for target in'))?.run;
    for (const asset of [
      'ulsp-windows-x64.zip',
      'install.sh',
      'install.ps1',
      `"ulsp_\${version}_amd64.deb"`,
      `"ulsp_\${version}_arm64.deb"`,
      `"ulsp-\${version}-1.x86_64.rpm"`,
      `"ulsp-\${version}-1.aarch64.rpm"`,
    ]) {
      expect(presence).toContain(asset);
    }
  });

  it('sign reads the results of its needs: one that ran out of time is cancelled, not failed', () => {
    expect(release.sign?.if?.replace(/\s+/g, ' ')).toBe(
      "${{ !cancelled() && needs.verify.result == 'success' && " +
        "!contains(needs.*.result, 'failure') && !contains(needs.*.result, 'cancelled') }}",
    );
    // `failure()` is false for it in every other job too.
    for (const file of ['release.yml', 'images.yml'] as const)
      expect(text[file]).not.toMatch(/if:.*failure\(\)/);
  });

  it('sign signs SHA256SUMS with minisign, checks it against the shipped key, and uploads it', async () => {
    const pub = (await Bun.file(`${REPO_ROOT}/packaging/minisign.pub`).text()).split('\n')[1];
    const steps = release.sign?.steps ?? [];
    const at = steps.findIndex((step) => step.run?.includes('minisign -S'));
    const signing = steps[at];
    expect(signing?.env?.ULSP_MINISIGN_KEY).toBe(`\${{ secrets.ULSP_MINISIGN_KEY }}`);
    expect(signing?.env?.MINISIGN_PUBKEY).toBe(pub as string);
    expect(signing?.run).toContain('::error::the ULSP_MINISIGN_KEY secret is not set');
    expect(signing?.run).toContain(
      'minisign -V -P "$MINISIGN_PUBKEY" -m SHA256SUMS -x SHA256SUMS.minisig',
    );
    expect(at).toBeGreaterThan(steps.findIndex((step) => step.name === 'SHA256SUMS'));
    const upload = steps.find((step) => step.with?.name === 'dist-signed');
    expect(upload?.with?.path).toContain('dist/SHA256SUMS.minisig');
  });

  it('each secret reaches only the job that uses it', () => {
    const holders: Record<string, string[]> = {};
    for (const [id, job] of Object.entries(release)) {
      for (const [, name] of JSON.stringify(job).matchAll(/secrets\.(\w+)/g)) {
        holders[name as string] = [...new Set([...(holders[name as string] ?? []), id])];
      }
    }
    expect(holders).toEqual({
      ULSP_MINISIGN_KEY: ['sign'],
      HOMEBREW_TAP_TOKEN: ['homebrew'],
    });
  });

  it('optional channels skip with a notice when their token is absent, and run after the release', () => {
    for (const [id, secret] of [['homebrew', 'HOMEBREW_TAP_TOKEN']] as const) {
      const job = release[id] as Job;
      expect(needsOf(job)).toContain('publish');
      const [check, ...rest] = job.steps;
      expect(check?.id).toBe('token');
      expect(check?.run).toContain(`::notice::${secret} is not set`);
      expect(check?.run).toContain('present=false');
      expect(rest.length).toBeGreaterThan(0);
      for (const step of rest) expect(step.if).toBe("steps.token.outputs.present == 'true'");
    }
  });

  it('npm publishes by trusted publishing: OIDC in the npm-publish environment, no token', () => {
    const npm = release.npm as Job & {
      environment?: { name: string };
    };
    expect(npm.environment?.name).toBe('npm-publish');
    expect(npm.permissions).toEqual({ contents: 'read', 'id-token': 'write' });
    const node = npm.steps.find((step) => step.uses?.startsWith('actions/setup-node@'));
    // registry-url writes an .npmrc whose empty token npm prefers over OIDC.
    expect(node?.with).toEqual({ 'node-version': '22.14.0', 'package-manager-cache': false });
    const run = npm.steps.map((step) => step.run ?? '').join('\n');
    // 11.6.x lost sigstore on a global install; 11.5.2 is the pin until a fix ships.
    expect(run).toContain('npm install -g npm@11.5.2');
    expect(run).not.toContain('.npmrc');
    expect(run).not.toContain('NPM_TOKEN');
  });

  it('npm fails, never skips, until the one-time bootstrap is done', () => {
    const steps = (release.npm as Job).steps;
    const bootstrap = steps.findIndex((step) => step.run?.includes('npm view "$name" name'));
    const publish = steps.findIndex((step) => step.run?.includes('npm publish'));
    expect(bootstrap).toBeGreaterThan(-1);
    expect(bootstrap).toBeLessThan(publish);
    expect(steps[bootstrap]?.run).toContain('releasing.md § npm bootstrap');
    // An existing package without its Trusted Publisher fails at publish, not at
    // the bootstrap check: that error must name the fix too (v0.2.1 died ENEEDAUTH).
    expect(steps[publish]?.run).toContain('ENEEDAUTH');
    expect(steps[publish]?.run).toContain('npm bootstrap step 3');
    expect(steps[bootstrap]?.run).toContain('exit 1');
    for (const step of steps) expect(step.if).toBeUndefined();
  });

  // In which order, and when: scripts/release/npm-publish.test.ts runs the step.
  it('npm publishes what npm-packages built, one command each', () => {
    const run = release.npm?.steps.map((step) => step.run ?? '').join('\n') ?? '';
    expect(run).toContain('npm publish "./$tgz" --access public --ignore-scripts');
    expect(needsOf(release.npm)).toContain('npm-packages');
  });

  it('a dispatch from anything but a release tag is refused before checkout', () => {
    const [guard, checkout] = (release.verify as Job).steps;
    expect(checkout?.uses).toStartWith('actions/checkout@');
    expect(guard?.run).toContain('refs/tags/v[0-9]* | refs/tags/graph-lite-v[0-9]*) ;;');
    expect(guard?.run).toContain('"refs/tags/${TAG}" != "$REF"');
    expect(guard?.env).toEqual({
      REF: '$' + '{{ github.ref }}',
      TAG: '$' + '{{ inputs.tag }}',
    });
  });

  it('publish attaches the rendered manifests, and an engine release needs them', () => {
    expect(needsOf(release.publish)).toEqual(['sign', 'manifests', 'notes']);
    const run = release.publish?.steps.map((step) => step.run ?? '').join('\n') ?? '';
    expect(run).toContain('assets+=(manifests/*/*)');
    expect(needsOf(release.manifests)).toEqual(['sign']);
    expect(needsOf(release.homebrew)).toContain('manifests');
  });

  const imageSteps = (release.image as Job).steps;
  const placing = imageSteps.at(-1)?.run ?? '';

  it('makes the image of the signed tarballs, and only once the release is published', () => {
    // vX.Y.Z never moves and `latest` is a channel: neither may name a release that stays a draft.
    expect(needsOf(release.image)).toEqual(['publish']);
    expect(release.image?.if).toContain("needs.publish.result == 'success'");
    // A prerelease takes no name.
    expect(release.image?.if).toContain("!contains(github.ref_name, '-')");
    expect(release.image?.concurrency).toEqual({
      group: 'publish-ulsp-image',
      'cancel-in-progress': false,
    });
    const at = (part: string) => imageSteps.findIndex((step) => step.run?.includes(part));
    expect(at('sha256sum --check --strict --ignore-missing SHA256SUMS')).toBeGreaterThan(-1);
    expect(at('scripts/release/image.ts')).toBe(imageSteps.length - 1);
    // Nobody else pushes it, or compiles for it.
    for (const file of ['release.yml', 'images.yml', 'release-please.yml'])
      expect(everyWorkflow[file]).not.toContain('release.Dockerfile');
    for (const [file, body] of Object.entries(everyWorkflow))
      expect({ file, promotes: /imagetools create|docker push/.test(body) }).toEqual({
        file,
        promotes: false,
      });
  });

  /**
   * The arguments image.ts gets from release.yml's step at `tag`, with these releases out. A draft
   * and a release that was pulled (`gh release edit --prerelease`) are there too, newer than all:
   * the `gh` here leaves them out only when it is asked to, as the real one.
   */
  async function placed(tag: string, published: string[], pulled = 'v8.0.0'): Promise<string> {
    using scratch = scratchDir('ulsp-place-image-');
    await Bun.write(`${scratch.dir}/published`, published.map((t) => `${t}\n`).join(''));
    await Bun.write(
      `${scratch.dir}/gh`,
      `#!/bin/sh
case "$1 $2" in
  'release list')
    cat "${scratch.dir}/published"
    case "$*" in *--exclude-drafts*) ;; *) echo v9.0.0 ;; esac
    case "$*" in *--exclude-pre-releases*) ;; *) echo "${pulled}" ;; esac ;;
  'release view') [ "$3" = "${pulled}" ] && echo true || echo false ;;
  *) echo "unexpected: gh $*" >&2; exit 1 ;;
esac
`,
    );
    await Bun.write(`${scratch.dir}/bun`, '#!/bin/sh\necho "$*"\n');
    for (const name of ['gh', 'bun']) chmodSync(`${scratch.dir}/${name}`, 0o755);
    const { code, stdout, stderr } = await run(['bash', '-c', placing], REPO_ROOT, {
      ...process.env,
      PATH: `${scratch.dir}:${process.env.PATH}`,
      REF_NAME: tag,
      REPO: 'Some-Owner/universal-lsp',
    });
    expect({ code, stderr }).toEqual({ code: 0, stderr: '' });
    return stdout.trim();
  }

  it('moves latest to the newest release and never to the one that is run again', async () => {
    const command =
      'run scripts/release/image.ts --dist dist --image ghcr.io/some-owner/ulsp --version';
    const releases = ['graph-lite-v3.0.0', 'v1.10.0', 'v1.9.0', 'v2.0.0-beta.1'];
    expect(await placed('v1.10.0', releases)).toBe(`${command} 1.10.0 --latest`);
    expect(await placed('v1.9.0', releases)).toBe(`${command} 1.9.0`);
    // GitHub's list may be behind the release that was published a moment ago.
    expect(await placed('v1.11.0', releases)).toBe(`${command} 1.11.0 --latest`);
    // Pulled because it was bad, and its job is run again: the list does not have it on purpose.
    expect(await placed('v1.11.0', releases, 'v1.11.0')).toBe(`${command} 1.11.0`);
  });

  it('no job waits: a runner waiting is a runner the org lacks', () => {
    // Two of release.yml do. `verify` for CI's verdict, and nothing is built before it; `npm`
    // for the registry to serve what it took, of which nothing tells us (#429), 20 minutes at most.
    const polls = /\bsleep\b|--timeout-min|\buntil\b|\bwhile\b/;
    const waiting = (['images.yml', 'release.yml'] as const).flatMap((file) =>
      Object.entries(parsed[file].jobs)
        .filter(([, job]) => job.steps.some((step) => polls.test(step.run ?? '')))
        .map(([id]) => `${file}:${id}`),
    );
    expect(waiting).toEqual(['release.yml:verify', 'release.yml:npm']);
  });

  it('builds the toolchain image when its file changes, on main', () => {
    const { on, jobs } = parsed['images.yml'];
    expect(on).toEqual({
      push: { branches: ['main'], paths: ['docker/ci.Dockerfile'] },
      workflow_dispatch: null,
    } as unknown as Workflow['on']);
    expect(Object.values(jobs).map((job) => job.if)).toEqual(["github.ref == 'refs/heads/main'"]);
  });
});

describe('Dockerfiles', () => {
  it('pin every base image by digest, as the workflows do their services', async () => {
    // A tag is rebuilt under you; the digest is the bytes that were tested.
    for (const file of [
      'docker/release.Dockerfile',
      'docker/image.Dockerfile',
      'docker/ci.Dockerfile',
    ]) {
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
    const services = Object.entries(everyWorkflow).flatMap(([file, body]) =>
      [...body.matchAll(/^ {8}image: (\S+)$/gm)].map(([, image = '']) => ({ file, image })),
    );
    expect(services.map(({ file }) => file)).toEqual(['release-build.yml']);
    for (const { image } of services) expect(image).toMatch(/@sha256:[0-9a-f]{64}$/);
  });

  it('the toolchain image installs the bun version the repo pins', async () => {
    const pinned = (await Bun.file(`${REPO_ROOT}/.bun-version`).text()).trim();
    const dockerfile = await Bun.file(`${REPO_ROOT}/docker/ci.Dockerfile`).text();
    expect(dockerfile.match(/^ARG BUN_VERSION=(\S+)$/m)?.[1]).toBe(pinned);
  });

  it('the devcontainer builds the toolchain image, not a toolchain of its own', async () => {
    // One toolchain definition: a second one drifts from CI's clang-format major.
    const dc = await Bun.file(`${REPO_ROOT}/.devcontainer/devcontainer.json`).json();
    expect(dc.build).toEqual({ dockerfile: '../docker/ci.Dockerfile', context: '../docker' });
    expect(dc.image).toBeUndefined();
  });

  it('the release image is scratch and starts the MCP server in runner mode', async () => {
    const lines = (await Bun.file(`${REPO_ROOT}/docker/image.Dockerfile`).text()).split('\n');
    // A command line after the image is ulsp's own; without one it serves MCP.
    expect(lines.filter(Boolean).slice(-2)).toEqual([
      'ENTRYPOINT ["/ulsp"]',
      'CMD ["serve", "--mcp", "--no-daemon"]',
    ]);
    expect(lines.filter((line) => /^FROM\s/.test(line))).toEqual(['FROM scratch']);
    // Nothing is made here: what is in it was compiled, questioned and signed elsewhere.
    expect(lines.filter((line) => /^(?:RUN|ADD)\s/.test(line))).toEqual([]);
  });
});
