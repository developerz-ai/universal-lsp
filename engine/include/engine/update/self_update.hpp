// `ulsp update`: metadata → signature → checksum → archive → atomic
// replace (ADR 0016). Every input that a test needs to vary — the API base,
// the trusted key, the target path, the current version — is a field here, so
// the whole flow runs against a loopback fixture server.
#ifndef ULSP_ENGINE_UPDATE_SELF_UPDATE_HPP
#define ULSP_ENGINE_UPDATE_SELF_UPDATE_HPP

#include "engine/core/error.hpp"
#include "engine/update/http.hpp"
#include "engine/update/release.hpp"
#include "engine/update/verify.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <ostream>
#include <string>

namespace ulsp::update {

inline constexpr std::string_view kReleasesApi =
    "https://api.github.com/repos/developerz-ai/universal-lsp";

struct UpdateRequest {
    std::string api{kReleasesApi};
    Channel channel = Channel::stable;
    std::optional<Version> pinned;
    /// `--check`: report only.
    bool check_only = false;
    /// `--dry-run`: download and verify everything, replace nothing.
    bool dry_run = false;
    std::filesystem::path target;
    Version current;
    MinisignKey key;
    /// `linux-x64`, ...: selects `ulsp-<target>.tar.gz`.
    std::string release_target;
    HttpOptions http;
    /// How long the new binary may take to print its version. Generous: a system that scans
    /// a new program first does it here.
    std::chrono::milliseconds start_limit{30'000};
};

struct UpdateOutcome {
    enum class Kind : std::uint8_t { up_to_date, available, verified, updated };

    Kind kind = Kind::up_to_date;
    Version from;
    Version to;
};

/// Runs the flow; `log` gets one line per step. Every verification failure is an
/// `IntegrityError`, a new binary that does not start here an `IoError`, and both leave
/// `target` untouched.
core::Result<UpdateOutcome> self_update(const UpdateRequest& request, std::ostream& log);

/// The newest release on `channel`, for the update notice. Short timeout.
core::Result<Release> latest_release(const std::string& api, Channel channel,
                                     const HttpOptions& http);

} // namespace ulsp::update

#endif // ULSP_ENGINE_UPDATE_SELF_UPDATE_HPP
