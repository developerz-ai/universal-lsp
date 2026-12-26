/** The test binaries of a configured build tree, as `bin/dev test` needs to know them. */
import { existsSync, readFileSync } from 'node:fs';
import { basename, dirname, resolve } from 'node:path';
import { Glob } from 'bun';

import { REPO_ROOT } from './git.ts';
import type { Params, Suite } from './test-targets.ts';

/** Every gtest binary the tree builds, with its sources, from its compile database. */
export function suitesOf(database: string): Suite[] {
  const commands = JSON.parse(readFileSync(database, 'utf8')) as Array<{
    directory: string;
    file: string;
    output?: string;
    command?: string;
  }>;
  const suites = new Map<string, Suite>();
  for (const { directory, file, output, command = '' } of commands) {
    // Older CMakes leave `output` out; the compile command names the same object.
    const object = output ?? / -o (\S+)/.exec(command)?.[1] ?? '';
    const target = /^tests\/.*CMakeFiles\/([^/]+)\.dir\//.exec(object)?.[1];
    const path = resolve(directory, file);
    // A generated source (the precompiled header's stub) is written by the build.
    if (target === undefined || !existsSync(path)) continue;
    const text = readFileSync(path, 'utf8');
    const suite = suites.get(target) ?? { target, sources: [], golden: false };
    suite.sources.push(text);
    suite.golden ||= writesGoldens(path, text);
    suites.set(target, suite);
  }
  return [...suites.values()].filter((suite) =>
    suite.sources.some((text) => /^\s*(?:TYPED_)?TEST(?:_F|_P)?\(/m.test(text)),
  );
}

/** A suite rewrites its expected files when it, or a fixture header it reaches, reads the variable. */
function writesGoldens(path: string, text: string, seen = new Set<string>()): boolean {
  if (text.includes('"ULSP_UPDATE_GOLDEN"')) return true;
  const headers = [...text.matchAll(/^#include "([^"]+)"/gm)]
    .map((m) => resolve(dirname(path), m[1] ?? ''))
    .filter((header) => !seen.has(header) && existsSync(header));
  return headers.some((header) => {
    seen.add(header);
    return writesGoldens(header, readFileSync(header, 'utf8'), seen);
  });
}

/** Tests registered by a bare add_test: they run whatever binary they name. */
export function plainTests(buildDir: string): string[] {
  return [...new Glob('**/CTestTestfile.cmake').scanSync({ cwd: `${buildDir}/tests` })].flatMap(
    (file) =>
      [
        ...readFileSync(`${buildDir}/tests/${file}`, 'utf8').matchAll(
          /^add_test\((?:\[=*\[|"?)([^\]\s"]+)/gm,
        ),
      ].map((m) => m[1] ?? ''),
  );
}

/**
 * builtin_ids() and official_dirs() name languages: the plugins, and the pinned grammars.
 * languages() (random_saves_test.cpp) names those with a resolve fixture, typed_languages()
 * (types/golden_test.cpp) those with type rules: subsets of the same ids. samples()
 * (lsp_locals_test.cpp) names the files of its directory: a language, and `<language>.more`.
 */
export function languageParams(root: string = REPO_ROOT): Params {
  const manifest = JSON.parse(readFileSync(`${root}/third_party/manifest.json`, 'utf8')) as {
    dependencies: Array<{ languages?: Array<{ id: string }> }>;
  };
  const plugins = [...new Glob('*/plugin.lua').scanSync({ cwd: `${root}/plugins` })];
  const fixtures = [...new Glob('tests/analysis/fixtures/*/resolve/**').scanSync({ cwd: root })];
  const samples = [...new Glob('tests/engine/lsp/locals/*.txt').scanSync({ cwd: root })];
  const ids = [
    ...plugins.map((path) => path.split('/')[0] ?? ''),
    ...manifest.dependencies.flatMap((d) => (d.languages ?? []).map((l) => l.id)),
    ...fixtures.map((path) => path.split('/')[3] ?? ''),
    ...samples.map((path) => basename(path, '.txt')),
  ];
  return {
    generators: ['builtin_ids', 'official_dirs', 'languages', 'typed_languages', 'samples'],
    names: [...new Set(ids.map((id) => id.replace(/\W/g, '_')))],
  };
}
