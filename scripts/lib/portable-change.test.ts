import { describe, expect, it } from 'bun:test';

import { macosEngine, UNKNOWN_BASE, windowsEngine } from './affected.ts';
import { REPO_ROOT } from './git.ts';
import { portableChange, seenOffLinux } from './portable-change.ts';

const CI = '.github/workflows/ci.yml';
const LISTS = 'engine/CMakeLists.txt';
const tree = (files: Record<string, string>) => (path: string) => files[path];
/** What a cell sees of `path` when it goes from `before` to `after`. */
const seen = (path: string, before: string | undefined, after: string | undefined) =>
  seenOffLinux(
    [path],
    tree(before === undefined ? {} : { [path]: before }),
    tree(after === undefined ? {} : { [path]: after }),
  );

describe('the files of a change a macOS or Windows cell can see', () => {
  const lists = 'add_library(e a.cpp)\nif(WIN32)\n  target_sources(e PRIVATE b_win.cpp)\nendif()\n';

  it('leaves out a CMake file that only lists another source or suite', () => {
    expect(seen(LISTS, lists, lists.replace('a.cpp', 'a.cpp new.cpp'))).toEqual([]);
    const suite = 'ulsp_add_test(n_test SOURCES n_test.cpp ISOLATED "its tests set the umask")';
    expect(seen(LISTS, lists, `${lists}${suite}\n`)).toEqual([]);
  });

  it('tells a new suite from new flags under tests/analysis, whose suites the cells run too', () => {
    const suites = 'tests/analysis/CMakeLists.txt';
    const text = 'ulsp_add_test(analysis_robustness_test SOURCES r_test.cpp LINK a)\n';
    const flags = 'if(APPLE)\n  add_compile_options(-fno-inline)\nendif()\n';
    const cells = (after: string) => {
      const portable = seen(suites, text, after);
      return [macosEngine(portable), windowsEngine(portable)];
    };
    expect(cells(`${text}ulsp_add_test(analysis_new_test SOURCES n_test.cpp)\n`)).toEqual([
      false,
      false,
    ]);
    expect(cells(`${flags}${text}`)).toEqual([true, true]);
  });

  it('keeps one that changes how code is built, or what one system builds', () => {
    for (const after of [
      `${lists}target_compile_definitions(e PRIVATE X=1)\n`,
      lists.replace('b_win.cpp', 'b_win.cpp c.cpp'),
    ])
      expect(seen(LISTS, lists, after)).toEqual([LISTS]);
  });

  it('keeps ci.yml only when the cells it describes are other than they were', async () => {
    const yaml = await Bun.file(`${REPO_ROOT}/${CI}`).text();
    const edit = (from: string, to: string) => {
      expect(yaml).toContain(from);
      return yaml.replace(from, to);
    };
    expect(seen(CI, yaml, edit('name: Release build smoke', 'name: Smoke'))).toEqual([]);
    expect(seen(CI, yaml, edit('CCACHE_MAXSIZE: 1200M', 'CCACHE_MAXSIZE: 900M'))).toEqual([CI]);
    expect(seen(CI, yaml, edit('CPM_SOURCE_CACHE: ~/.cache/CPM', 'CPM_SOURCE_CACHE: /c'))).toEqual([
      CI,
    ]);
    // What cannot be read is a change.
    expect(seen(CI, yaml, 'jobs: [')).toEqual([CI]);
  });

  it('keeps every other file, and one that is new or gone', () => {
    expect(seen('engine/src/a.cpp', 'same', 'same')).toEqual(['engine/src/a.cpp']);
    for (const [before, after] of [
      [undefined, lists],
      [lists, undefined],
    ] as const)
      expect(seen(LISTS, before, after)).toEqual([LISTS]);
  });

  it('leaves nothing out when the base is not known', async () => {
    const all = [UNKNOWN_BASE, LISTS];
    expect(await portableChange('origin/main', all)).toEqual(all);
    expect(await portableChange('no-such-ref', [LISTS])).toEqual([LISTS]);
  });
});
