// The `ulsp` command line, declared once: every verb, its operands, flags,
// defaults, examples and exit codes are rows of one table (`commands()`,
// engine/src/cli/commands_*.cpp). The parser, `--help`, the usage errors, the shell
// completions and docs/engine/cli.md all come from it, so a flag exists in all of
// them or in none.
//
// Verbs, flags, defaults and exit codes are a public contract (docs/engine/stability.md):
// tests/engine/contract/ pins them.
#ifndef ULSP_ENGINE_CLI_COMMAND_HPP
#define ULSP_ENGINE_CLI_COMMAND_HPP

#include "engine/core/error.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::cli {

/// What the process answers with, whatever the verb. The names are the `status`
/// of a `--json` envelope.
enum class Exit : std::uint8_t {
    ok = 0,
    verdict_false = 1,
    usage = 2,
    unusable = 3,
    internal = 4,
};

struct ExitCode {
    Exit code = Exit::ok;
    std::string_view status;
    std::string_view meaning;
};

std::span<const ExitCode> exit_codes() noexcept;
std::string_view status_name(Exit exit) noexcept;

/// What a flag's value must be; the parser checks it.
enum class Value : std::uint8_t {
    none, // a switch
    text,
    path,     // a file or a directory: not empty, as an unset variable in a script is
    count,    // a whole number from `min` to `max`
    duration, // core::parse_duration: 7d, 12h
    size,     // core::parse_size: 512M, 4G
};

struct Flag {
    std::string_view name; // "--limit"
    std::string_view help;
    Value type = Value::none;
    std::string_view value = {}; // how usage spells it: "<n>"
    /// What it is when it is not given; "" when that is just "not given".
    std::string_view fallback = {};
    /// The only values accepted; empty: any.
    std::vector<std::string_view> choices = {};
    std::size_t min = 1;
    std::size_t max = SIZE_MAX;
    /// The variable that sets the default.
    std::string_view env = {};
    /// Flags of one group are alternatives: exactly one is given.
    std::string_view group = {};
    bool required = false;
    bool repeatable = false;
    /// A flag people try that this command does not take: why, and what to do. Not
    /// listed anywhere; the parser says this instead of "no option".
    std::string_view refused = {};
};

struct Operand {
    std::string_view name; // "path"
    std::string_view help;
    bool required = false;
    bool many = false;
    /// It names the repository, as `--root` does.
    bool workspace = false;
    std::vector<std::string_view> choices = {};
};

struct Command {
    std::string_view verb;
    /// "prune" of `cache prune`; empty for a verb of one word.
    std::string_view sub = {};
    /// The heading it is listed under.
    std::string_view group;
    /// One line, no full stop.
    std::string_view summary;
    /// More, for its own `--help`: whole lines.
    std::string_view details = {};
    std::vector<Operand> operands = {};
    std::vector<Flag> flags = {};
    /// Its usage when the operands and flags have several forms; else composed.
    std::string_view usage = {};
    /// What exit 1 says; empty: it never exits 1.
    std::string_view verdict = {};
    /// The MCP tool that answers the same question.
    std::string_view tool = {};
    std::vector<std::string_view> examples = {};

    std::string name() const;
    const Flag* flag(std::string_view name) const noexcept;
    bool takes(std::string_view name) const noexcept;
};

/// Every command, in the order help lists them.
std::span<const Command> commands();

/// The one spelled `verb sub`; nullptr when there is none.
const Command* find_command(std::string_view verb, std::string_view sub = {}) noexcept;

/// The command line is wrong (exit 2): the message names the word, what was meant
/// and the fix; `command()` is the one whose usage helps, when it got that far.
class UsageError final : public core::Error {
public:
    UsageError(std::string problem, std::string fix, const Command* command = nullptr)
        : core::Error(core::ErrorCode::config, "the command line", std::move(problem),
                      std::move(fix)),
          command_(command) {}

    const Command* command() const noexcept { return command_; }

private:
    const Command* command_;
};

/// One command line, checked against its row: every flag is one the command
/// takes, every value is of its type, every operand is there.
struct Parsed {
    const Command* command = nullptr;
    /// `--help`, `-h` or `help`: nothing is to run. `topic` is what it is about
    /// ("cache prune", "cache"; "" for the whole command line).
    bool help = false;
    std::string topic;
    std::vector<std::string> positional;
    std::map<std::string, std::vector<std::string>, std::less<>> flags;

    bool has(std::string_view flag) const { return flags.contains(flag); }

    /// The value given; nullopt when it was not.
    std::optional<std::string> value(std::string_view flag) const;

    /// Every value given of a repeatable flag.
    std::vector<std::string> values(std::string_view flag) const;

    /// The value given, or the table's default. Asking for a flag that has
    /// neither is an InvariantError.
    std::string text(std::string_view flag) const;
    std::size_t number(std::string_view flag) const;
};

/// `args` excludes argv[0]. `--flag=value` and `--flag value` are the same; `--`
/// ends the flags; `-` is an operand (stdin). Throws UsageError.
Parsed parse(std::span<const std::string_view> args);

/// "ulsp search <query...> [--limit <n>] [--root <dir>] [--json]"
std::string usage_line(const Command& command);

/// What `ulsp --help` prints (`topic` empty), or `ulsp <topic> --help`: one command,
/// or every one of a verb. Throws UsageError for an unknown topic.
std::string help_text(std::string_view topic);

/// The completion script for `shell` (bash, zsh, fish).
std::string completions(std::string_view shell);

} // namespace ulsp::cli

#endif // ULSP_ENGINE_CLI_COMMAND_HPP
