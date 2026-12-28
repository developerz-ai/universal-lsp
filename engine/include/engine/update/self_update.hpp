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
#include <functional>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>
#include <vector>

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
    /// Asked last, with the new binary verified and ready: false leaves the old one.
    std::function<bool()> still_wanted = {};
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

/// Downloads and verifies `release` and puts it in the place of `request.target`, or
/// replaces nothing with `dry_run`. Fails as `self_update` does, and as `Cancelled` when it
/// is not `still_wanted`. `target_move_error`, if provided, is set only for a failed Windows
/// move of the installed target to its rollback path with successful stage cleanup.
core::Result<std::monostate> install_release(const UpdateRequest& request, const Release& release,
                                             std::ostream& log,
                                             std::error_code* target_move_error = nullptr);

/// The newest few releases, newest first, of either channel and any version: for what asks
/// every day, where the whole list grows by 60 KB with each release.
core::Result<std::vector<Release>> recent_releases(const std::string& api, const HttpOptions& http);

} // namespace ulsp::update

#endif // ULSP_ENGINE_UPDATE_SELF_UPDATE_HPP
