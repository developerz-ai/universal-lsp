import { expect, it } from 'bun:test';
import { join } from 'node:path';

import { REPO_ROOT } from '../lib/git.ts';

// The registry is Windows' own: install-smoke.ts runs `-AddToPath` there, in release-build.yml.
it('install.ps1 takes PATH unexpanded and writes it as the kind it was', async () => {
  const script = await Bun.file(join(REPO_ROOT, 'scripts/install/install.ps1')).text();
  const code = script.replace(/^\s*#.*$/gm, '');
  expect(code).toMatch(/\.GetValue\('Path', '', 'DoNotExpandEnvironmentNames'\)/);
  expect(code).toMatch(/Set-ItemProperty .*-Name Path .*-Type \$kind/);
  // Expanded when it is read, and plain text when it is written: every %VAR% in it is gone.
  expect(code).not.toMatch(/\[Environment\]::[GS]etEnvironmentVariable\('Path'/i);
});
