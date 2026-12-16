// The `ulsp` binary's batch verbs (plan 101 slice 14): init, sync, index,
// status, search, symbol, relations, impact, path, affected, cycles,
// settle, doctor — plus `--version` and `serve`, forwarded to the runner.
// cli/main.cpp only forwards argv here; everything is testable in-process.
//
// Exit codes are verdicts (dz contract #4), documented and tested:
//   0 ok · 1 verdict false · 2 usage · 3 index unusable · 4 internal error
// `--json` prints one envelope: {status, summary, data, next}.
#ifndef ULSP_ENGINE_CLI_CLI_HPP
#define ULSP_ENGINE_CLI_CLI_HPP

#include "engine/cache/location.hpp"
#include "engine/core/clock.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <span>
#include <string>
#include <string_view>

namespace ulsp::cli {

/// What the running daemon answers to a control command ("status", "stats"), or a
/// line starting "daemon: " when there is no answer. Bounded in time.
using AskDaemon = std::function<std::string(std::string_view command)>;

enum class Exit : std::uint8_t {
    ok = 0,
    verdict_false = 1,
    usage = 2,
    unusable = 3,
    internal = 4,
};

/// The process's outside: injected so tests run verbs in-process.
struct CliEnv {
    std::filesystem::path cwd;
    cache::CacheEnv cache;
    std::istream& in;
    std::ostream& out;
    std::ostream& err;
    const core::Clock& clock;
    /// For `report`; the CLI itself sits below the daemon and cannot reach it.
    AskDaemon ask_daemon = {};
};

/// Runs one command line (`args` excludes argv[0]).
Exit run(std::span<const std::string_view> args, const CliEnv& env);

/// `main`: the real environment, `serve` and `--version` included.
int run_main(std::span<const std::string_view> args, AskDaemon ask_daemon);

} // namespace ulsp::cli

#endif // ULSP_ENGINE_CLI_CLI_HPP
