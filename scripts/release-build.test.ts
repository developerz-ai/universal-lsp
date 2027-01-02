import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from './lib/git.ts';
import { PACKAGES } from './release/install-smoke.ts';
import { TARGETS } from './release/package.ts';

/**
 * release-build.yml makes the files of an engine release: called by release.yml at a tag, and
 * by itself, their rehearsal, on a pull request that changes the recipe. Held here: that there
 * is one recipe, that a rehearsal can do no harm, and that nothing is left out of one.
 */
interface Step {
  name?: string;
  if?: string;
  uses?: string;
  run?: string;
  with?: Record<string, string>;
}
interface Job {
  if?: string;
  uses?: string;
  secrets?: unknown;
  needs?: string | string[];
  env?: Record<string, string>;
  strategy?: { matrix: { include: Array<Record<string, string>> } };
  steps?: Step[];
}
interface Workflow {
  on: Record<string, { paths?: string[] } | null>;
  jobs: Record<string, Job>;
}

const FILE = '.github/workflows/release-build.yml';
const read = (file: string) => Bun.file(`${REPO_ROOT}/${file}`).text();
const text = await read(FILE);
const { on, jobs } = Bun.YAML.parse(text) as Workflow;
const releaseText = await read('.github/workflows/release.yml');
const release = (Bun.YAML.parse(releaseText) as Workflow).jobs;

const runsOf = (job: Job | undefined) => job?.steps?.map((step) => step.run ?? '') ?? [];
const cellsOf = (job: Job | undefined) => job?.strategy?.matrix.include ?? [];

describe('release-build.yml', () => {
  it('is the one recipe: a release calls it, and builds nothing itself', () => {
    expect(release.build?.uses).toBe(`./${FILE}`);
    expect(release.build?.needs).toBe('tag');
    for (const made of ['buildx build', 'native-build.ts --target', 'package.ts', 'nfpm'])
      expect({ made, here: text.includes(made), there: releaseText.includes(made) }).toEqual({
        made,
        here: true,
        there: false,
      });
  });

  it('runs at a release, by hand and for its own recipe, on no schedule and at no merge', () => {
    expect(Object.keys(on)).toEqual(['workflow_call', 'workflow_dispatch', 'pull_request']);
    expect(Object.keys(on.pull_request ?? {})).toEqual(['paths']);
  });

  it('is given no secret, so a pull request runs all of it', () => {
    // Its rights are held by release-parity.test.ts: `contents: read`, and no job asks for more.
    expect(text).not.toMatch(/\bsecrets\b\s*[.:[]|github\.token/);
    expect(release.build?.secrets).toBeUndefined();
  });

  it('is rehearsed when a file it names changes', async () => {
    const runs = Object.values(jobs).flatMap(runsOf).join('\n');
    const named = [...runs.matchAll(/(?:scripts|docker|packaging)\/[\w./-]+\.\w+/g)].map(
      ([path]) => path,
    );
    const uploaded = jobs.installers?.steps?.at(-1)?.with?.path?.trim().split('\n') ?? [];
    // What those read that is the release's alone: the image's context, the preset, its flags.
    // Not the version: every push to main writes it anew into the release pull request.
    // The profile of the compiler, which is asked inside the build of each system whether it fits.
    // And what image.ts reads, what keeps the exceptions of the Windows binary whole, and the
    // templates of the manifests: of the tap's directory the release reads nothing.
    const read =
      '.dockerignore CMakePresets.json cmake/BuildSpeed.cmake cmake/ReleaseStatic.cmake ' +
      'cmake/profiles/** cmake/windows_pch_exceptions.hpp docker/image.Dockerfile docker/smoke.sh ' +
      'scripts/lib/windows-throws.ts scripts/release/thread-stack.ts ' +
      'packaging/homebrew/ulsp.rb.tmpl packaging/mcp/** packaging/scoop/** packaging/winget/**';
    // The scripts that go into the image. What else the scripts import is no reason: over three weeks
    // of main that were 11 rehearsals more, and one for these. Their tests run in each pull request.
    const recipe = await Bun.file(`${REPO_ROOT}/docker/release.Dockerfile`).text();
    const copied = [...recipe.matchAll(/^COPY (scripts\/.+) \S+$/gm)].flatMap(([, files = '']) =>
      files.split(' '),
    );
    expect(copied).toContain('scripts/lib/compile-commands.ts');
    expect(on.pull_request?.paths?.sort()).toEqual(
      [...new Set([FILE, ...named, ...uploaded, ...copied, ...read.split(' ')])].sort(),
    );
  });

  it('is rehearsed once for each recipe on a pull request, and never skipped at a release', () => {
    // Three of ten green rehearsals in two days repeated the last one's recipe, 105 machine
    // minutes each; one held the macOS machines that the required checks waited 14 minutes for.
    const { plan, rehearsed, ...rest } = jobs;
    const [checkout, mark] = plan?.steps ?? [];
    // Elsewhere no step runs, so `rehearsed` is empty and all is built.
    for (const step of [checkout, mark])
      expect(step?.if).toBe("github.event_name == 'pull_request'");
    // Looked up by the content of what starts it: a list of its own could miss a file.
    const key = mark?.with?.key ?? '';
    const hashed = [...key.matchAll(/'([^']+)'/g)].map(([, path = '']) => path);
    expect(hashed.sort()).toEqual(on.pull_request?.paths?.sort() ?? []);
    expect(key).toStartWith('rehearsed-$' + '{{ hashFiles(');
    // An exact key: a neighbour's mark proves nothing.
    expect(mark?.with?.['restore-keys']).toBeUndefined();
    const needsOf = (job: Job | undefined) => [job?.needs ?? []].flat();
    for (const [id, job] of Object.entries(rest))
      expect({ id, gated: job.if === "needs.plan.outputs.rehearsed != 'true'" }).toEqual({
        id,
        gated: needsOf(job).includes('plan'),
      });
    expect(Object.values(rest).filter((job) => needsOf(job).length === 0)).toEqual([]);
    // Marked when all of it was green, by default of an `if` that asks for no status.
    expect(needsOf(rehearsed).sort()).toEqual(['plan', ...Object.keys(rest)].sort());
    expect(rehearsed?.if).toBe("github.event_name == 'pull_request'");
    expect(rehearsed?.steps?.at(-1)?.with?.key).toBe('$' + '{{ needs.plan.outputs.mark }}');
  });

  it('takes its version from the tree, which `tag` has compared with the tag', () => {
    expect(text).not.toContain('github.ref_name');
    expect(runsOf(release.tag).join('\n')).toContain('version-check.ts --tag "$REF_NAME"');
    // Each binary says it itself. The native ones: in native-build.ts, before the smoke.
    expect(runsOf(jobs.linux)).toContain(
      'bun run scripts/release/version-check.ts --binary out/ulsp',
    );
  });

  it('questions the binary it ships, on every target, before it packages it', () => {
    // The suite runs on a dev build; this one is optimised, stripped and static.
    for (const [job, binary] of [
      [jobs.linux, 'out/ulsp'],
      [jobs.native, '"$BINARY"'],
    ] as const) {
      const runs = runsOf(job);
      const smoke = runs.indexOf(`bun run scripts/binary-smoke.ts --release ${binary}`);
      const packaged = runs.findIndex((run) => run.includes('scripts/release/package.ts'));
      expect(smoke).toBeGreaterThan(-1);
      expect(packaged).toBeGreaterThan(smoke);
    }
  });

  it('installs what it made of every target, on a machine that has its CPU', () => {
    const cells = cellsOf(jobs.install);
    const runners = (list: Array<Record<string, string>>) =>
      Object.fromEntries(list.map(({ target, runner }) => [target, runner]));
    expect(cells.map(({ target }) => target ?? '')).toEqual([...TARGETS]);
    // darwin-x64 is built on arm64, where Rosetta runs it: this is the one time an Intel Mac does.
    expect(runners(cells)).toEqual({
      ...runners([jobs.linux, jobs.native].flatMap((job) => cellsOf(job))),
      'darwin-x64': 'macos-15-intel',
    });
    // Each cell takes its own target's files. A pattern that matches nothing is no error of the
    // download's: install-smoke.ts then finds no tarball.
    const made = new Set(
      Object.values(jobs).flatMap((job) =>
        (job.steps ?? [])
          .filter((step) => step.uses?.startsWith('actions/upload-artifact@'))
          .flatMap((step) => {
            const name = step.with?.name ?? '';
            return cellsOf(job).length > 0
              ? cellsOf(job).map(({ target = '' }) => name.replace(/\$\{\{.*\}\}/, target))
              : [name];
          }),
      ),
    );
    const taken = cells.map(({ target = '', files = '' }) => {
      const glob = new Bun.Glob(files);
      return [target, [...made].filter((name) => glob.match(name)).sort()];
    });
    expect(Object.fromEntries(taken)).toEqual({
      'linux-x64': ['dist-linux-packages', 'dist-linux-x64'],
      'linux-arm64': ['dist-linux-arm64', 'dist-linux-packages'],
      'darwin-arm64': ['dist-darwin-arm64'],
      'darwin-x64': ['dist-darwin-x64'],
      'windows-x64': ['dist-windows-x64-zip'],
    });
    expect([jobs.install?.needs].flat().sort()).toEqual(
      ['linux', 'native', 'windows-zip', 'linux-packages'].sort(),
    );
  });

  it('makes the manifests of the very archives, among the files that are signed', () => {
    const { needs, if: when, steps = [] } = jobs.manifests ?? {};
    // Skipped with them, where the recipe was rehearsed.
    expect({ needs, when }).toEqual({ needs: ['linux', 'native', 'windows-zip'], when: undefined });
    // `sign` takes what is called so, and `publish` nothing else.
    expect(steps.at(-1)?.with?.name).toBe('dist-manifests');
    const [archives] = steps.flatMap((step) => step.with?.pattern ?? []);
    const glob = new Bun.Glob(archives ?? '');
    const taken = ['zip', ...TARGETS].filter((name) =>
      glob.match(name === 'zip' ? 'dist-windows-x64-zip' : `dist-${name}`),
    );
    expect(taken).toEqual(['zip', ...TARGETS.filter((target) => target !== 'windows-x64')]);
  });

  it('makes the image of its tarballs on both CPUs, by the script that will publish it', () => {
    // #447: a release compiled each Linux binary a second time, for the image alone.
    expect(cellsOf(jobs.image)).toEqual(cellsOf(jobs.linux));
    expect(jobs.image?.needs).toBe('linux');
    const made = runsOf(jobs.image).at(-1) ?? '';
    const placed = runsOf(release.image).at(-1) ?? '';
    for (const run of [made, placed])
      expect(run).toContain('bun run scripts/release/image.ts --dist dist');
    // To a registry that goes with the job. The release's own gets its tags from release.yml alone.
    expect(made).toContain('--image localhost:5000/ulsp');
    expect(text).not.toContain('ghcr.io');
    const compiles = [text, releaseText].flatMap((body) => body.match(/-f docker\/\S+/g) ?? []);
    expect(compiles).toEqual(['-f docker/release.Dockerfile']);
  });

  it('holds what the packaged binary costs to the last release, before a tag and not at one', () => {
    // At a tag nothing can be mended any more, and `sign` would wait for it.
    expect(jobs.cost).toMatchObject({ needs: 'linux', if: "github.ref_type != 'tag'" });
    expect(jobs.cost?.steps?.map((step) => step.with?.name ?? '')).toContain('dist-linux-x64');
    expect(runsOf(jobs.cost).at(-1)).toContain(
      'scripts/perf/release-cost.ts dist/ulsp-linux-x64/bin/ulsp',
    );
  });

  it('nfpm is a pinned release whose checksum is verified before it runs', () => {
    const job = jobs['linux-packages'];
    expect(job?.env?.NFPM_VERSION).toMatch(/^\d+\.\d+\.\d+$/);
    expect(job?.env?.NFPM_SHA256).toMatch(/^[0-9a-f]{64}$/);
    const install = runsOf(job).find((run) => run.includes('nfpm.tar.gz')) ?? '';
    expect(install).toContain(`releases/download/v\${NFPM_VERSION}/`);
    expect(install.indexOf('sha256sum --check --strict')).toBeGreaterThan(-1);
    expect(install.indexOf('sha256sum --check --strict')).toBeLessThan(install.indexOf('tar -xzf'));
  });

  it('packages the shell completions, which the packaging step makes', async () => {
    const { contents } = Bun.YAML.parse(await read('packaging/nfpm/nfpm.yaml')) as {
      contents: Array<{ src: string; dst: string; packager?: string }>;
    };
    const step = runsOf(jobs['linux-packages']).find((run) => run.includes('nfpm" package')) ?? '';
    const shells = /for shell in ([^;]+); do/.exec(step)?.[1]?.split(' ') ?? [];
    expect(step).toContain('completions "$shell" > "$stage/completions/ulsp.$shell"');
    const made = shells.map((shell) => `./completions/ulsp.${shell}`);
    const shipped = contents.map(({ src }) => src).filter((src) => src !== './ulsp');
    expect([...new Set(shipped)].sort()).toEqual(made.sort());
    for (const packager of ['deb', 'rpm'])
      expect(
        contents.filter((one) => one.packager === undefined || one.packager === packager),
      ).toHaveLength(1 + shells.length);
  });

  it('names the deb and rpm as `ulsp` and the installed-package check do', async () => {
    // `ulsp update` tells their users which file to install; local_test.cpp pins what it prints.
    const told = await read('tests/engine/update/local_test.cpp');
    const required = [
      ...runsOf(release.sign)
        .join('\n')
        .matchAll(/"(ulsp[_-]\$\{version\}[^"]+\.(?:deb|rpm))"/g),
    ].map(([, file = '']) => file.replaceAll('$' + '{version}', '1.2.3'));
    for (const file of required) expect(told).toContain(`/${file}`);
    expect(required.sort()).toEqual(
      PACKAGES.flatMap(({ file }) => ['x64', 'arm64'].map((arch) => file('1.2.3', arch))).sort(),
    );
  });
});
