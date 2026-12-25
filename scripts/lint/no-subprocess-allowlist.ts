/**
 * Files allowed to start a process, by repo-relative path. Path-pinned: a whole
 * directory is never allowlisted, so a second spawn site cannot hide beside the
 * first.
 *
 * Both start ulsp itself, never another tool: the shim its daemon, as `<self> daemon run`
 * (ADR 0013), and once a day the update it is due, as `<self> update --auto=run` (ADR 0033);
 * and `ulsp update` the verified binary it is about to install, once, as `--version`
 * (ADR 0016). Nothing that serves reaches the second file.
 */
export const ALLOWLIST: string[] = [
  'engine/src/daemon/spawn.cpp',
  'engine/src/update/start_check.cpp',
];
