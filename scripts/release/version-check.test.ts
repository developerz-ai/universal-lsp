import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from '../lib/git.ts';
import {
  cmakeProjectVersion,
  headerVersion,
  VERSION_HEADER,
  versionProblems,
} from './version-check.ts';

const header = (major: number, minor: number, patch: number, str: string) =>
  `#define ULSP_VERSION_MAJOR ${major}\n#define ULSP_VERSION_MINOR ${minor}\n` +
  `#define ULSP_VERSION_PATCH ${patch}\n#define ULSP_VERSION_STRING "${str}"\n`;

describe('release version check', () => {
  it('reads the header version and refuses macros that disagree with each other', () => {
    expect(headerVersion(header(1, 2, 3, '1.2.3'))).toBe('1.2.3');
    expect(() => headerVersion(header(1, 2, 4, '1.2.3'))).toThrow(/spell 1\.2\.4/);
    expect(() => headerVersion('#define ULSP_VERSION_MAJOR 1\n')).toThrow(/ULSP_VERSION_MINOR/);
  });

  it('reads the CMake project version', () => {
    expect(
      cmakeProjectVersion('project(universal-lsp\n    VERSION 1.2.3\n    LANGUAGES CXX)'),
    ).toBe('1.2.3');
    expect(() => cmakeProjectVersion('project(other VERSION 1.2.3)')).toThrow(/project\(/);
  });

  it('passes when tag, header, CMake and binary all say the same version', () => {
    expect(
      versionProblems({ header: '1.2.3', cmake: '1.2.3', tag: 'v1.2.3', binary: '1.2.3\n' }),
    ).toEqual([]);
    expect(versionProblems({ header: '1.2.3', cmake: '1.2.3' })).toEqual([]);
  });

  it('names each disagreement', () => {
    const problems = versionProblems({
      header: '1.2.3',
      cmake: '1.2.2',
      tag: 'v1.3.0',
      binary: '1.2.2\n',
    });
    expect(problems).toHaveLength(3);
    expect(problems[0]).toContain('CMakeLists.txt project VERSION is 1.2.2');
    expect(problems[1]).toContain('tag is v1.3.0');
    expect(problems[2]).toContain('`ulsp --version` printed "1.2.2\\n"');
  });

  it('rejects a tag without the v, a pre-release header, and decorated binary output', () => {
    expect(versionProblems({ header: '1.2.3', cmake: '1.2.3', tag: '1.2.3' })).toHaveLength(1);
    expect(versionProblems({ header: '1.2.3-rc1', cmake: '1.2.3-rc1' })).toHaveLength(1);
    expect(
      versionProblems({ header: '1.2.3', cmake: '1.2.3', binary: 'ulsp 1.2.3\n' }),
    ).toHaveLength(1);
    expect(versionProblems({ header: '1.2.3', cmake: '1.2.3', binary: '1.2.3' })).toHaveLength(1);
  });

  it('holds for this tree: the header and CMakeLists.txt agree', async () => {
    const versions = {
      header: headerVersion(await Bun.file(`${REPO_ROOT}/${VERSION_HEADER}`).text()),
      cmake: cmakeProjectVersion(await Bun.file(`${REPO_ROOT}/CMakeLists.txt`).text()),
    };
    expect(versionProblems(versions)).toEqual([]);
  });
});
