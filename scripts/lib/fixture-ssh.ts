/**
 * For a test of what pushes and then asks GitHub: `origin` of a clone is `git@github.com:<slug>.git`,
 * and its ssh is a script that serves `<base>/<name>.git` of this machine, whoever the owner is.
 */
import { chmodSync } from 'node:fs';

import { run } from './cmd.ts';

export async function sshTo(base: string, clone: string, slug: string): Promise<void> {
  const ssh = `${base}/ssh`;
  // git calls it with `git-receive-pack 'acme/widget.git'` as the last argument.
  await Bun.write(
    ssh,
    `#!/bin/sh
for last; do :; done
verb=\${last%% *}
name=\${last##*/}
exec "$verb" "${base}/\${name%\\'}"
`,
  );
  chmodSync(ssh, 0o755);
  for (const setting of [
    ['core.sshCommand', ssh],
    ['remote.origin.url', `git@github.com:${slug}.git`],
  ]) {
    const done = await run(['git', 'config', ...setting], clone);
    if (done.code !== 0) throw new Error(`git config ${setting[0]}: ${done.stderr}`);
  }
}
