// Release metadata from the GitHub Releases API, and which release a channel
// selects. Engine releases are tagged `vX.Y.Z[-pre]`; graph-lite shares the
// repository with `graph-lite-v*` tags, so "latest" is computed here from the
// list, never taken from GitHub's single `latest` pointer.
#ifndef ULSP_ENGINE_UPDATE_RELEASE_HPP
#define ULSP_ENGINE_UPDATE_RELEASE_HPP

#include "engine/core/error.hpp"

#include <chrono>
#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::update {

struct Version {
    std::uint32_t major = 0;
    std::uint32_t minor = 0;
    std::uint32_t patch = 0;
    /// Dot-separated SemVer prerelease identifiers; empty for a release.
    std::string prerelease;

    std::string to_string() const;
    /// SemVer 2.0.0 precedence (build metadata is not accepted at all).
    std::strong_ordering operator<=>(const Version& other) const;
    bool operator==(const Version& other) const = default;
};

/// `X.Y.Z` or `X.Y.Z-pre`, with an optional leading `v`.
std::optional<Version> parse_version(std::string_view text);

enum class Channel : std::uint8_t { stable, beta };

struct Release {
    std::string tag;
    Version version;
    bool prerelease = false;
    /// Asset name → download URL.
    std::map<std::string, std::string, std::less<>> assets;
    /// When it was made public; nothing where the metadata does not say it as GitHub does.
    std::optional<std::chrono::system_clock::time_point> published;
};

/// `2026-12-25T06:30:00Z`, a time as GitHub writes it, and nothing else.
std::optional<std::chrono::system_clock::time_point> parse_utc(std::string_view text);

/// Parses `GET /repos/{owner}/{repo}/releases` (an array) or `/releases/tags/<tag>`
/// (one object). Drafts and
/// non-engine tags are dropped; a malformed document is an error.
core::Result<std::vector<Release>> parse_releases(std::string_view json);

/// The newest release `channel` allows (`stable` skips prereleases), or the
/// one tagged `pinned` when given. Nothing found is an error naming why.
core::Result<Release> select_release(const std::vector<Release>& releases, Channel channel,
                                     const std::optional<Version>& pinned);

} // namespace ulsp::update

#endif // ULSP_ENGINE_UPDATE_RELEASE_HPP
