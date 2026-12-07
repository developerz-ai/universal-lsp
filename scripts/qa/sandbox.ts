/**
 * `bin/qa sandbox` — the built test binaries and `ulsp` in a container with no
 * compilers, no git and no network (spec §13, ADR 0003). The image is
 * tests/qa/sandbox/Dockerfile; the source + build tree is mounted read-only at its
 * own absolute path so CTest's recorded commands run unchanged. Skips when docker
 * is unavailable. Needs a full `bin/dev build` first (it runs what CTest knows).
 */
import { copyFileSync, mkdirSync, writeFileSync } from 'node:fs';
import { basename, join } from 'node:path';

import { has, run } from '../lib/cmd.ts';
import { fail, ok, step, warn } from '../lib/log.ts';
import { REPO_ROOT, Scratch, ulspBin } from './lib/paths.ts';
import { QaError } from './lib/stats.ts';

const IMAGE = 'ulsp-qa-sandbox';
/** Must be absent inside the sandbox; the run fails before any test if one is present. */
export const FORBIDDEN = ['cc', 'gcc', 'g++', 'c++', 'clang', 'clang++', 'git', 'curl', 'wget'];

export interface CtestCommand {
  name: string;
  command: string[];
  cwd: string;
}

/** `ctest --show-only=json-v1` → runnable tests. An unbuilt test is an error, not a skip. */
export function parseCtest(json: unknown): CtestCommand[] {
  const tests = (json as { tests?: unknown[] })?.tests;
  if (!Array.isArray(tests)) throw new QaError('ctest JSON has no tests array');
  return tests.map((t) => {
    const e = t as {
      name: string;
      command?: string[];
      properties?: Array<{ name: string; value: unknown }>;
    };
    if (!e.command?.length) {
      throw new QaError(`${e.name} is not built (fix: bin/dev build, then re-run bin/qa sandbox)`);
    }
    const cwd = e.properties?.find((p) => p.name === 'WORKING_DIRECTORY')?.value;
    return { name: e.name, command: e.command, cwd: typeof cwd === 'string' ? cwd : REPO_ROOT };
  });
}

/** POSIX single-quote escaping. */
export const shq = (s: string) => `'${s.replaceAll("'", `'\\''`)}'`;

/** The script the container runs: assert the sandbox, then every test, then a ulsp smoke. */
export function sandboxScript(tests: CtestCommand[], ulsp: string, fixture: string): string {
  const lines = [
    '#!/bin/sh',
    'set -u',
    'fails=0',
    `for b in ${FORBIDDEN.map(shq).join(' ')}; do`,
    '  if command -v "$b" >/dev/null 2>&1; then echo "SANDBOX-BROKEN $b is present"; exit 3; fi',
    'done',
    'echo "sandbox ok: no compiler, git or fetcher on PATH"',
  ];
  for (const t of tests) {
    lines.push(
      `if (cd ${shq(t.cwd)} && ${t.command.map(shq).join(' ')} >/tmp/out.txt 2>&1); then echo "PASS ${t.name}"; else echo "FAIL ${t.name}"; tail -n 30 /tmp/out.txt; fails=$((fails+1)); fi`,
    );
  }
  lines.push(
    `mkdir -p /work/ws && cp -R ${shq(fixture)}/. /work/ws/`,
    `if XDG_CACHE_HOME=/work/cache ${shq(ulsp)} init --json /work/ws >/tmp/init.txt 2>&1 && XDG_CACHE_HOME=/work/cache ${shq(ulsp)} status --strict /work/ws >/dev/null 2>&1; then echo "PASS ulsp init+status in sandbox"; else echo "FAIL ulsp init+status in sandbox"; cat /tmp/init.txt; fails=$((fails+1)); fi`,
    'echo "failures: $fails"',
    'exit $fails',
  );
  return `${lines.join('\n')}\n`;
}

/**
 * The C++ runtime the binaries were linked against, from `ldd` output. A dev box's
 * toolchain can be newer than the image's libstdc++; shipping the binary's own
 * runtime libraries keeps the check about tools, not about distro versions.
 */
export const RUNTIME_LIBS = /^(libstdc\+\+\.so\.\d+|libgcc_s\.so\.\d+)$/;

export function runtimeLibs(ldd: string): string[] {
  const out: string[] = [];
  for (const line of ldd.split('\n')) {
    const m = /^\s*(\S+) => (\/\S+)/.exec(line);
    if (m?.[1] && m[2] && RUNTIME_LIBS.test(m[1]) && !out.includes(m[2])) out.push(m[2]);
  }
  return out;
}

export interface SandboxSummary {
  passed: string[];
  failed: string[];
  broken: string | null;
}

export function summarize(output: string): SandboxSummary {
  const lines = output.split('\n');
  return {
    passed: lines.filter((l) => l.startsWith('PASS ')).map((l) => l.slice(5)),
    failed: lines.filter((l) => l.startsWith('FAIL ')).map((l) => l.slice(5)),
    broken: lines.find((l) => l.startsWith('SANDBOX-BROKEN ')) ?? null,
  };
}

export async function sandboxMain(_args: string[]): Promise<number> {
  if (!(await has('docker')) || (await run(['docker', 'info'])).code !== 0) {
    warn('sandbox skipped: docker is not available');
    return 0;
  }
  const bin = ulspBin();
  const show = await run(['ctest', '--preset', 'dev', '--show-only=json-v1'], REPO_ROOT);
  if (show.code !== 0) throw new QaError(`ctest --show-only failed: ${show.stderr.trim()}`);
  const tests = parseCtest(JSON.parse(show.stdout));
  step(`building ${IMAGE} from tests/qa/sandbox/Dockerfile`);
  const build = await run([
    'docker',
    'build',
    '-q',
    '-t',
    IMAGE,
    join(REPO_ROOT, 'tests/qa/sandbox'),
  ]);
  if (build.code !== 0) throw new QaError(`docker build failed: ${build.stderr.trim()}`);

  using scratch = new Scratch('sandbox');
  const work = join(scratch.dir, 'work');
  mkdirSync(work, { recursive: true });
  const libs = join(scratch.dir, 'libs');
  mkdirSync(libs, { recursive: true });
  for (const lib of runtimeLibs((await run(['ldd', bin])).stdout)) {
    copyFileSync(lib, join(libs, basename(lib)));
  }
  const script = join(scratch.dir, 'run.sh');
  writeFileSync(
    script,
    sandboxScript(tests, bin, join(REPO_ROOT, 'tests/engine/fixtures/polyglot')),
    { mode: 0o755 },
  );
  step(`running ${tests.length} test binaries + a ulsp smoke with --network none`);
  const res = await run([
    'docker',
    'run',
    '--rm',
    '--network',
    'none',
    '--user',
    `${process.getuid?.() ?? 65534}:${process.getgid?.() ?? 65534}`,
    '-e',
    'HOME=/tmp',
    '-e',
    'LD_LIBRARY_PATH=/runtime-libs',
    '-v',
    `${libs}:/runtime-libs:ro`,
    '-v',
    `${REPO_ROOT}:${REPO_ROOT}:ro`,
    '-v',
    `${work}:/work`,
    '-v',
    `${script}:/run.sh:ro`,
    IMAGE,
    '/bin/sh',
    '/run.sh',
  ]);
  const s = summarize(res.stdout);
  if (s.broken) throw new QaError(`the sandbox image is not a sandbox: ${s.broken}`);
  for (const f of s.failed) fail(`in sandbox: ${f}`);
  if (res.code !== 0 && s.failed.length === 0) {
    throw new QaError(`docker run exited ${res.code}: ${res.stderr.trim().slice(0, 400)}`);
  }
  console.log(
    `\nsandbox: ${s.passed.length} passed, ${s.failed.length} failed (no compiler, git or network)\n`,
  );
  if (s.failed.length) {
    console.log(
      res.stdout
        .split('\n')
        .filter((l) => !l.startsWith('PASS '))
        .join('\n'),
    );
    return 1;
  }
  ok('every test passes without a toolchain, git or network');
  return 0;
}
