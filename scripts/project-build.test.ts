import { describe, expect, it } from 'bun:test';

import { run } from './lib/cmd.ts';
import { DEEP_STEPS } from './lib/deep.ts';
import { GATE_STEPS, stepCommand } from './lib/gate.ts';
import { REPO_ROOT } from './lib/git.ts';
import { type CorpusRepo, loadManifest, validateManifest } from './qa/corpus-manifest.ts';
import { scipMain } from './qa/scip.ts';

/**
 * A corpus project's own build (a Cargo build script, a procedural macro, a setup.py, a
 * Gradle or npm hook) is a stranger's program. It runs on a machine that is thrown away
 * after the job, never on a developer's: one workflow, and nothing else in the repository,
 * passes the flag that allows it.
 */
const FLAG = '--allow-project-build';
const WORKFLOW = '.github/workflows/rust-truth.yml';
const rows = (await loadManifest()).repos.filter((r) => r.scip);
const building = rows.filter((r) => r.scip?.runsProjectBuild).map((r) => r.name);

interface Job {
  'runs-on': string;
  permissions?: Record<string, string>;
  steps: Array<{ uses?: string; run?: string }>;
}

describe("a corpus project's own build", () => {
  it('is left out of every local run, with the reason and where it runs', () => {
    expect(building).toEqual(['ripgrep']);
    const steps = [...GATE_STEPS, ...DEEP_STEPS];
    expect(steps.map(stepCommand).filter((c) => c.includes(FLAG))).toEqual([]);
    const left = steps.filter((s) => s.leftOut !== undefined);
    expect(left.map((s) => s.argv.at(-1))).toEqual(building);
    for (const { leftOut } of left) expect(leftOut).toContain(WORKFLOW);
  });

  it('is refused by bin/qa scip without the flag, before anything is downloaded', async () => {
    for (const name of building)
      await expect(scipMain([name])).rejects.toThrow(/build scripts.*disposable/s);
  });

  it('is allowed by one workflow alone', async () => {
    // The override: git refuses --untracked where the user's config recurses into submodules.
    const grep = ['git', '-c', 'submodule.recurse=false', 'grep', '--untracked', '-lF', '-e', FLAG];
    const { code, stdout, stderr } = await run(grep, REPO_ROOT);
    expect({ code, stderr }).toEqual({ code: 0, stderr: '' });
    const passing = stdout
      .split('\n')
      .filter((f) => f && !f.endsWith('.md') && !f.startsWith('scripts/qa/'))
      .filter((f) => f !== 'scripts/project-build.test.ts');
    expect(passing).toEqual([WORKFLOW]);
  });

  it('runs there with nothing worth taking: no secret, no write scope, no saved cache', async () => {
    const text = await Bun.file(`${REPO_ROOT}/${WORKFLOW}`).text();
    const { on, permissions, jobs } = Bun.YAML.parse(text) as {
      on: Record<string, unknown>;
      permissions: Record<string, string>;
      jobs: Record<string, Job>;
    };
    expect(Object.keys(on)).toEqual(['workflow_dispatch']);
    expect(permissions).toEqual({ contents: 'read' });
    const [job, ...others] = Object.values(jobs) as [Job, ...Job[]];
    expect(others).toEqual([]);
    expect(job['runs-on']).toBe('ubuntu-latest');
    expect(job.permissions).toBeUndefined();
    expect(text).not.toMatch(/secrets\.|github\.token|GITHUB_TOKEN|id-token/);
    const actions = job.steps.flatMap((s) => s.uses?.split('@')[0] ?? []);
    expect(actions.filter((a) => /^actions\/cache(?:\/save)?$/.test(a))).toEqual([]);
    const runs = job.steps.map((s) => s.run ?? '').join('\n');
    for (const name of building) expect(runs).toContain(`bin/qa scip ${name} ${FLAG}`);
  });
});

const GO = '{tools}/scip-go';
const PLUGIN = '-Xplugin:scip -sourceroot:{root} -targetroot:{scratch}/targetroot';

describe('the manifest says which indexer builds what it reads', () => {
  const errors = (commands: string[][], runsProjectBuild?: boolean) => {
    const row = { ...rows[0], scip: { indexer: 'tool@1.2.3', commands, runsProjectBuild } };
    return validateManifest({ repos: [row as CorpusRepo] }).join('\n');
  };

  it.each([
    [['cargo', 'fetch', '--locked']],
    [['{tools}/rust-analyzer', 'scip', '.']],
    [['go', 'generate', './...']],
    [['npm', 'ci']],
    [['./gradlew', 'build']],
    [['mvn', 'package']],
    [['python3', 'setup.py', 'build']],
    [['sh', '-c', 'make']],
    [['{tools}/scip-go']],
    [['env', 'CGO_ENABLED=0', 'GOPROXY=off', '{tools}/scip-go']],
    [['javac', '-d', '{scratch}']],
    [['java', '-jar', 'gradle-wrapper.jar']],
    [['{tools}/scip-python', 'index']],
    // The effective value is the last assignment: the safe one first does not count.
    [['env', 'CGO_ENABLED=0', 'CGO_ENABLED=1', 'GOPROXY=off', 'GOTOOLCHAIN=local', GO]],
    [['env', 'CGO_ENABLED=0', 'GOPROXY=off', 'GOTOOLCHAIN=local', 'CGO_ENABLED=1', GO]],
    [['env', 'CGO_ENABLED=0', 'GOPROXY=off', 'GOPROXY=direct', 'GOTOOLCHAIN=local', GO]],
    // A guarded variable as an argument, not in the environment, guards nothing.
    [['env', 'GOPROXY=off', 'GOTOOLCHAIN=local', GO, 'CGO_ENABLED=0']],
    [['env', 'PYTHONSAFEPATH=1', 'PYTHONSAFEPATH=', '{tools}/scip-python', 'index']],
    // javac keeps the last -proc: and runs any -processor it is given.
    [
      [
        'javac',
        '-classpath',
        '{scratch}/scip-plugin.jar',
        '-proc:none',
        '-proc:full',
        '-d',
        '{scratch}',
      ],
    ],
    [
      [
        'javac',
        '-classpath',
        '{scratch}/scip-plugin.jar',
        '-proc:full',
        '-proc:none',
        '-d',
        '{scratch}',
      ],
    ],
    [
      [
        'javac',
        '-classpath',
        '{scratch}/scip-plugin.jar',
        '-proc:none',
        '-processor',
        'x.Evil',
        '-d',
        '{scratch}',
      ],
    ],
    [
      [
        'javac',
        '-classpath',
        '{scratch}/scip-plugin.jar',
        '-proc:none',
        '--processor-path',
        'evil.jar',
        '-d',
        '{scratch}',
      ],
    ],
    [
      [
        'javac',
        '-classpath',
        '{scratch}/scip-plugin.jar',
        '-proc:none',
        '-processorpath',
        'evil.jar',
        '-d',
        '{scratch}',
      ],
    ],
    [
      [
        'javac',
        '-classpath',
        '{scratch}/scip-plugin.jar',
        '-proc:none',
        '-J-javaagent:evil.jar',
        '-d',
        '{scratch}',
      ],
    ],
    // The option belongs to javac, not to its environment.
    [['env', '-proc:none', 'javac', '-d', '{scratch}']],
    // Only the variables a reader needs: any other (LD_PRELOAD, PYTHONPATH) runs code.
    [['env', 'PYTHONSAFEPATH=1', 'LD_PRELOAD=/x.so', '{tools}/scip-python', 'index']],
    [['env', 'NODE_OPTIONS=--require=./x.js', '{tools}/scip-typescript', 'index']],
    [
      [
        'env',
        'GOTOOLCHAIN=local',
        'GOPROXY=off',
        'GOFLAGS=-mod=mod',
        'CGO_ENABLED=0',
        'CC=./x',
        GO,
      ],
    ],
    // An argument file is arguments nobody read; only the source list bin/qa writes is one.
    [
      [
        'javac',
        '-classpath',
        '{scratch}/scip-plugin.jar',
        '-proc:none',
        '-d',
        '{scratch}/classes',
        '@{root}/args.txt',
      ],
    ],
    [
      [
        'javac',
        '-classpath',
        '{scratch}/scip-plugin.jar',
        '-proc:none',
        '-d',
        '{scratch}/classes',
        '@{sources}',
        '-Xplugin:other',
      ],
    ],
    // Only the pinned JAR on the classpath: without -classpath javac searches the project's
    // directory, where a plugin that auto-starts runs with no -Xplugin, named or not.
    [['javac', '-proc:none', '-d', '{scratch}/classes', '@{sources}']],
    [['javac', '-proc:none', '-d', '{scratch}/classes', PLUGIN, '@{sources}']],
    [['javac', '-proc:none', '-classpath', '{root}/lib.jar', PLUGIN, '@{sources}']],
    [['javac', '-proc:none', '-classpath', '{scratch}/scip-plugin.jar:{root}', PLUGIN]],
    // An argument no reader is known to take is refused, not trusted.
    [['{tools}/scip-ruby', 'lib', '--index-file', '{out}', '--evil']],
    [['{tools}/scip-typescript', 'index', '--output', '{out}', '--infer-tsconfig']],
    [['java', '-jar', '{tools}/scip-java', 'aggregate', '-Dx=y', '--output', '{out}']],
    [['{tools}/scip-clang', '--compdb-path={compdb}', '--index-output-path={out}', '--x']],
  ])('%j must be declared, or named as a command that only reads', (command) => {
    expect(errors([command])).toContain('scip.runsProjectBuild must be true');
    expect(errors([command], true)).toBe('');
  });

  it('every checked-in row passes, and undeclaring the one that builds does not', () => {
    for (const { name, scip } of rows) {
      const undeclared = errors(scip?.commands ?? [], undefined);
      expect({ name, refused: undeclared !== '' }).toEqual({
        name,
        refused: building.includes(name),
      });
    }
  });
});
