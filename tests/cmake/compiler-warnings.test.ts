import { describe, expect, it } from 'bun:test';

import { readFileSync } from 'node:fs';
import { join } from 'node:path';

import { REPO_ROOT } from '../../scripts/lib/git.ts';

const WARNINGS_CMAKE = join(REPO_ROOT, 'cmake', 'CompilerWarnings.cmake');
const source = () => readFileSync(WARNINGS_CMAKE, 'utf8');

/** Strip CMake comments so a flag mentioned only in prose cannot pass a guard. */
function code(text: string): string {
  return text
    .split('\n')
    .map((line) => line.replace(/#.*$/, ''))
    .join('\n');
}

describe('cmake/CompilerWarnings.cmake relr probe', () => {
  it('keeps --as-needed unconditional and never adds relr without a probe', () => {
    const active = code(source());
    expect(active).toContain('add_link_options(-Wl,--as-needed)');
    // relr is added only after an executed probe; an unconditional flag would
    // appear before the cross-compile escape hatch.
    const beforeProbe = active.split('if(CMAKE_CROSSCOMPILING)')[0] ?? '';
    expect(beforeProbe).not.toContain('pack-relative-relocs');
    expect(active).toContain('return()');
    expect(active).toMatch(
      /if\(_ulsp_relr_supported\)\s*\n\s*add_link_options\(-Wl,-z,pack-relative-relocs\)/,
    );
  });

  it('probes with an executed program, not just a link, and fails closed', () => {
    const active = code(source());
    expect(active).toContain('try_run(');
    expect(active).toContain('set(_ulsp_relr_supported FALSE)');
    expect(active).toContain('if(_ulsp_relr_probe_linked AND _ulsp_relr_probe_exit EQUAL 0)');
    expect(active).toContain('set(_ulsp_relr_supported TRUE)');
    // An old kernel is the failure mode: a link-only probe would say yes.
    expect(active).toContain('LINK_OPTIONS -Wl,-z,pack-relative-relocs');
  });
});
