/**
 * Files allowed to start a process, by repo-relative path. Path-pinned: a whole
 * directory is never allowlisted, so a second spawn site cannot hide beside the
 * first.
 *
 * The one entry is the shim's daemon spawn (ADR 0013): it starts this same
 * binary as `<self> daemon run`, never another tool.
 */
export const ALLOWLIST: string[] = ['engine/src/daemon/spawn.cpp'];
