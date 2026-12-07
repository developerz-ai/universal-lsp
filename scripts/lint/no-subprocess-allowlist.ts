/**
 * Files allowed to start a process, by repo-relative path. Path-pinned: a whole
 * directory is never allowlisted, so a second spawn site cannot hide beside the
 * first.
 *
 * The one planned entry is the shim's daemon spawn (ADR 0013: it spawns this
 * same binary, never another tool). Empty until that file exists.
 */
export const ALLOWLIST: string[] = [];
