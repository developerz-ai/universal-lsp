// Which build this is: what a crash address must be read against.
#ifndef ULSP_ENGINE_CRASH_BUILD_HPP
#define ULSP_ENGINE_CRASH_BUILD_HPP

#include <string_view>

namespace ulsp::crash {

/// The commit a release was built from (-DULSP_COMMIT, set by the release
/// recipes); "unknown" in a development build, whose configured commit would go
/// stale with the next commit.
std::string_view build_commit() noexcept;

/// The release target this was built for: "linux-x64", "darwin-arm64", ...
/// (scripts/release/package.ts, TARGETS).
std::string_view build_platform() noexcept;

/// What the linker stamped into this executable, lower-case hex: the GNU build
/// id, the Mach-O UUID, or the PDB GUID + age. The separate symbols carry the
/// same one. "" when the linker stamped none.
std::string_view build_id() noexcept;

} // namespace ulsp::crash

#endif // ULSP_ENGINE_CRASH_BUILD_HPP
