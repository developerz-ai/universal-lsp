import { expect, it } from 'bun:test';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { formattable } from './format-exempt.ts';
import { REPO_ROOT } from './git.ts';

it('exempts what the nearest .clang-format disables, and nothing else', async () => {
  const root = mkdtempSync(join(tmpdir(), 'ulsp-format-'));
  try {
    for (const [file, text] of Object.entries({
      '.clang-format': 'BasedOnStyle: LLVM\n',
      'lib/third_party/.clang-format': 'DisableFormat: true\nSortIncludes: Never\n',
      'lib/third_party/ours/.clang-format': 'BasedOnStyle: LLVM\n',
      'lib/partial/.clang-format': 'Language: ObjC\nDisableFormat: true\n',
    }))
      await Bun.write(join(root, file), text);
    const files = [
      'lib/third_party/own.h',
      'lib/third_party/x/x.h',
      'lib/third_party/ours/y.h',
      'lib/a.cpp',
      'lib/partial/z.h',
    ];
    // Re-enabled below a directory whose own source is exempt.
    expect(formattable(root, files)).toEqual([
      'lib/third_party/ours/y.h',
      'lib/a.cpp',
      'lib/partial/z.h',
    ]);
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

it('exempts the vendored xxhash here, whose one header cost 44 s and 3.4 GiB', () => {
  const files = ['graph-lite/third_party/xxhash/xxhash.h', 'graph-lite/src/store.cpp'];
  expect(formattable(REPO_ROOT, files)).toEqual(['graph-lite/src/store.cpp']);
});
