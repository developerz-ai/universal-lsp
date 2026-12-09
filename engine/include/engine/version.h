// Engine version, negotiated with clients at `initialize` and reported by the
// stdio shim's daemon handshake — a version mismatch there must respawn the
// daemon rather than speak an older protocol (docs/spec.md §6.3).
#ifndef ULSP_ENGINE_VERSION_H
#define ULSP_ENGINE_VERSION_H

// Bumped by the release PR (release-please-config.json), never by hand: it
// rewrites each marked line. Guard: scripts/lint/version-sync.ts.
// x-release-please-start-major
#define ULSP_VERSION_MAJOR 0
// x-release-please-end
// x-release-please-start-minor
#define ULSP_VERSION_MINOR 2
// x-release-please-end
// x-release-please-start-patch
#define ULSP_VERSION_PATCH 1
// x-release-please-end
#define ULSP_VERSION_STRING "0.2.1" // x-release-please-version

namespace ulsp {

/// Version string of the linked engine, e.g. "0.0.1".
const char* version_string() noexcept;

} // namespace ulsp

#endif // ULSP_ENGINE_VERSION_H
