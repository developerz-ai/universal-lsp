// The `ulsp` command line, run: `run` parses one against the command table
// (engine/cli/command.hpp), answers it, prints the answer or the error, and returns
// its exit code (dz contract #4). cli/main.cpp and daemon/main.cpp only forward argv
// here through engine/daemon/entry; everything is testable in-process.
#ifndef ULSP_ENGINE_CLI_CLI_HPP
#define ULSP_ENGINE_CLI_CLI_HPP

#include "engine/cache/location.hpp"
#include "engine/cli/answer.hpp"
#include "engine/cli/command.hpp"
#include "engine/core/clock.hpp"
#include "engine/workspace/gitignore.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::cli {

/// What the running daemon answers to a control command ("status", "stats"), or a
/// line starting "daemon: " when there is no answer. Bounded in time.
using AskDaemon = std::function<std::string(std::string_view command)>;

/// Whether one agent or editor is set up to start ulsp, for `ulsp doctor`.
struct ClientSetup {
    enum class State : std::uint8_t {
        absent,      // no ulsp entry
        current,     // the entry this version writes
        outdated,    // an earlier version's: `ulsp install --client <name>` updates it
        by_hand,     // an entry `ulsp install` did not write
        unreadable,  // the file is there and cannot be read
        interrupted, // the file is gone: an edit that was killed left it at `leftover`
    };

    std::string client;
    State state = State::absent;
    std::filesystem::path file;
    /// Why it is unreadable.
    std::string problem;
    /// Where an edit that was killed left what the file, or another of the client's,
    /// held before; else empty.
    std::filesystem::path leftover = {};
    /// The command line of its entry, where the client reads a repository's `.mcp.json` as well.
    std::string starts = {};
};

/// The ulsp entry in the `.mcp.json` a repository shares, for `ulsp doctor`
/// (engine/install/project_entry.hpp).
struct ProjectEntry {
    enum class State : std::uint8_t {
        no_file,
        absent,     // the file has no ulsp entry
        shared,     // what `ulsp install --project` writes: it starts with and without ulsp
        needs_ulsp, // `ulsp` or a path to it: it fails for whoever has none
        fetches,    // npx or bunx alone: it asks the network where ulsp is installed too
        reworded,   // an earlier wording of `shared`
        own,        // it starts something else
        unreadable,
        interrupted, // gone: an edit that was killed left it at `leftover`
    };

    State state = State::no_file;
    std::filesystem::path file;
    /// Why it is unreadable.
    std::string problem;
    /// Where an edit that was killed left what the file held before; else empty.
    std::filesystem::path leftover = {};
    /// The command line of its entry.
    std::string starts = {};
};

/// Two ulsp entries for one client in one repository, its own and the shared one.
struct TwoEntries {
    std::string problem;
    std::string advice;
};

/// Where `client`'s own entry and `project`'s start ulsp by different command lines: Claude Code
/// takes one of them and warns of "conflicting scopes". Nullopt when only one is there, or both
/// say the same.
std::optional<TwoEntries> two_entries(const ClientSetup& client, const ProjectEntry& project);

/// Whether this ulsp keeps itself up to date, for `ulsp doctor` and `ulsp daemon status`.
struct UpdateStanding {
    bool automatic = false;
    /// It should, and something is in the way.
    bool wrong = false;
    /// All of it, for a person.
    std::string line;
    /// A command worth running, or what to change; "" when nothing.
    std::string fix;
    /// Fills in the `updates` of `--json` (docs/engine/cli-json.md).
    std::function<void(rpc::MutDoc&, rpc::MutVal)> fill = {};
};

/// What the command line asks of the libraries above this one, which it cannot reach.
struct Outside {
    /// For `report` and `doctor`.
    AskDaemon ask_daemon = {};
    /// For `doctor`.
    std::function<std::vector<ClientSetup>()> clients = {};
    /// For `doctor`: the entry of the repository at `root`.
    std::function<ProjectEntry(const std::filesystem::path& root)> project = {};
    /// For `doctor` and `daemon status`.
    std::function<UpdateStanding()> updates = {};
    /// For `serve` through the daemon, once its session is open: whether to start
    /// `ulsp update --auto run`. Asks no network.
    std::function<bool()> update_due = {};
    /// The commands they run: serve, daemon, service, install, uninstall, plugin, update.
    Handlers handlers = {};
};

/// The process's outside: injected so tests run commands in-process.
struct CliEnv {
    std::filesystem::path cwd;
    cache::CacheEnv cache;
    std::istream& in;
    std::ostream& out;
    std::ostream& err;
    const core::Clock& clock;
    Outside outside = {};
    /// The user's own ignore rules: the same files as in the daemon's index.
    workspace::GitEnv git = {};
    /// A person reads `err`: a long index says there how far it is.
    bool err_is_terminal = false;
};

/// Runs one command line (`args` excludes argv[0]).
Exit run(std::span<const std::string_view> args, const CliEnv& env);

/// `run` over the real environment.
int run_main(std::span<const std::string_view> args, Outside outside);

} // namespace ulsp::cli

#endif // ULSP_ENGINE_CLI_CLI_HPP
