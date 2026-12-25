/**
 * Refuses a Bun older than `.bun-version`. Preloaded by bunfig.toml into every `bun run` and
 * `bun test` at the repo root, and by the two bin/ commands that stay where they were typed: a
 * module of the script itself would come too late, after whatever the older Bun cannot parse or
 * import. So this file says nothing an old Bun does not understand.
 *
 * A newer one may run: CI has the pinned one, and `bun upgrade` installs no other than the newest.
 */
import { readFileSync } from 'node:fs';

const needed = readFileSync(`${import.meta.dir}/../../.bun-version`, 'utf8').trim();
if (Bun.semver.order(Bun.version, needed) < 0) {
  console.error(
    `This repository needs Bun ${needed} or newer, and this is Bun ${Bun.version} (${process.execPath}).\n` +
      'Run: bun upgrade\n' +
      `Or, for the very one CI has: curl -fsSL https://bun.com/install | bash -s bun-v${needed}`,
  );
  process.exit(1);
}
