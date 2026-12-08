// Pulls the one executable out of a release tarball (`ulsp-<target>/bin/ulsp`,
// the layout scripts/release/package.ts pins). Called only on bytes whose
// sha256 is already verified against the signed SHA256SUMS (ADR 0016); the
// bounds checks are still all here, because "verified" is not "well-formed".
#ifndef ULSP_ENGINE_UPDATE_ARCHIVE_HPP
#define ULSP_ENGINE_UPDATE_ARCHIVE_HPP

#include "engine/core/error.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace ulsp::update {

/// Inflates a single-member gzip stream. Refuses output above `max_size`.
core::Result<std::string> gunzip(std::string_view gz, std::size_t max_size);

/// The contents of the regular file at exactly `path` (a leading `./` is
/// tolerated) in a ustar/pax archive. Absent, duplicated, or not a regular
/// file is an error.
core::Result<std::string> tar_member(std::string_view tar, std::string_view path);

} // namespace ulsp::update

#endif // ULSP_ENGINE_UPDATE_ARCHIVE_HPP
