import { describe, expect, it } from 'bun:test';
import { join } from 'node:path';
import { REPO_ROOT } from '../lib/git.ts';
import {
  hostProblem,
  NATIVE_TARGETS,
  parseArgs,
  parseSetOutput,
  prependPath,
  VS_COMPONENTS,
  windowsDevEnvironment,
} from './native-build.ts';
import { TARGETS } from './package.ts';

describe('native release build', () => {
  it('builds exactly the packager targets that are not Linux', () => {
    expect([...NATIVE_TARGETS].sort()).toEqual(
      TARGETS.filter((t) => !t.startsWith('linux-')).sort(),
    );
  });

  it('takes one mode and refuses anything else by name', () => {
    expect(parseArgs(['--target', 'darwin-arm64'])).toEqual({
      kind: 'target',
      target: 'darwin-arm64',
    });
    expect(parseArgs(['--graph-lite'])).toEqual({ kind: 'graph-lite' });
    // The whole suite, built and run: release.yml. A cell of ci.yml names its part.
    const whole = { suite: 'whole', shard: '1/1' };
    const both = [
      { phase: 'build', ...whole },
      { phase: 'test', ...whole },
    ];
    expect(parseArgs(['--windows-dev'])).toEqual({ kind: 'windows-dev', parts: both });
    expect(parseArgs(['--macos-dev'])).toEqual({ kind: 'macos-dev', parts: both });
    expect(parseArgs(['--macos-dev', 'test', 'platform', '2/2'])).toEqual({
      kind: 'macos-dev',
      parts: [{ phase: 'test', suite: 'platform', shard: '2/2' }],
    });
    for (const part of [
      ['build'],
      ['build', 'none', '1/1'],
      ['run', 'whole', '1/1'],
      ['build', 'whole', ''],
    ])
      expect(() => parseArgs(['--windows-dev', ...part])).toThrow(/usage/);
    expect(() => parseArgs(['--target', 'linux-x64'])).toThrow(/'linux-x64': expected one of/);
    expect(() => parseArgs([])).toThrow(/got: nothing/);
    expect(() => parseArgs(['--target'])).toThrow(/usage/);
    expect(() => parseArgs(['--graph-lite', '--target', 'darwin-x64'])).toThrow(/usage/);
  });

  it('builds a target only on its own OS and CPU: these are not cross-compiles', () => {
    expect(hostProblem('darwin-arm64', 'darwin', 'arm64')).toBeUndefined();
    expect(hostProblem('darwin-x64', 'darwin', 'x64')).toBeUndefined();
    expect(hostProblem('windows-x64', 'win32', 'x64')).toBeUndefined();
    // Rosetta or a mislabelled runner would ship the wrong architecture under the right name.
    expect(hostProblem('darwin-x64', 'darwin', 'arm64')).toBe(
      'darwin-x64 builds natively on darwin/x64; this host is darwin/arm64',
    );
    expect(hostProblem('windows-x64', 'linux', 'x64')).toContain('this host is linux/x64');
  });

  it("reads vcvars64's environment from `set`, without cmd's drive pseudo-variables", () => {
    const out =
      '=C:=C:\\work\r\nPath=C:\\VS\\bin;C:\\Windows\r\nINCLUDE=C:\\VS\\include\r\nEMPTY=\r\n';
    expect(parseSetOutput(out)).toEqual({
      Path: 'C:\\VS\\bin;C:\\Windows',
      INCLUDE: 'C:\\VS\\include',
      EMPTY: '',
    });
  });

  it("puts Visual Studio's LLVM first on the path, under the key Windows already uses", () => {
    // Two keys differing only in case would leave which PATH wins to the spawner.
    expect(prependPath({ Path: 'C:\\Windows', X: '1' }, 'C:\\VS\\Llvm\\x64\\bin')).toEqual({
      Path: 'C:\\VS\\Llvm\\x64\\bin;C:\\Windows',
      X: '1',
    });
    expect(prependPath({}, 'C:\\llvm')).toEqual({ PATH: 'C:\\llvm' });
  });

  it('makes the shared graph-lite DLL visible to Windows test discovery and execution', () => {
    const env = windowsDevEnvironment({ Path: 'C:\\Windows', INCLUDE: 'sdk' }, 4);
    expect(env).toEqual({
      Path: `${join(REPO_ROOT, 'build', 'dev', 'graph-lite')};C:\\Windows`,
      INCLUDE: 'sdk',
      CTEST_PARALLEL_LEVEL: '4',
    });
  });

  it('requires the Visual Studio clang, so its STL never meets an older standalone LLVM', () => {
    expect(VS_COMPONENTS).toContain('Microsoft.VisualStudio.Component.VC.Llvm.Clang');
  });
});
