import { describe, expect, it } from 'bun:test';
import { writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { scratchDir } from './scratch.ts';
import { suitesOf } from './suites.ts';

describe('the suites that write expected files', () => {
  it('are found through every fixture header, which may include one another', () => {
    using scratch = scratchDir('suites-');
    const source = (name: string, text: string) => {
      const file = join(scratch.dir, name);
      writeFileSync(file, text);
      return file;
    };
    source('goldens.hpp', '#include "fixture.hpp"\nstd::getenv("ULSP_UPDATE_GOLDEN");\n');
    source('fixture.hpp', '#include "goldens.hpp"\n');
    source('plain.hpp', '// ULSP_UPDATE_GOLDEN=1 rewrites what another suite reads\n');
    const command = (target: string, include: string) => ({
      directory: scratch.dir,
      file: source(`${target}.cpp`, `#include "${include}"\nTEST(Shop, Opens) {}\n`),
      output: `tests/engine/CMakeFiles/${target}.dir/${target}.cpp.o`,
    });
    const database = source(
      'compile_commands.json',
      JSON.stringify([command('writes_test', 'fixture.hpp'), command('reads_test', 'plain.hpp')]),
    );
    const golden = Object.fromEntries(suitesOf(database).map((s) => [s.target, s.golden]));
    expect(golden).toEqual({ writes_test: true, reads_test: false });
  });
});
