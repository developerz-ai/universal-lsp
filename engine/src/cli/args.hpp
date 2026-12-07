// The `ulsp` argument parser: table-driven, no dependency. A verb declares
// its flags and how many positionals it takes; anything else is a usage
// error naming the argument and the fix (exit 2).
#ifndef ULSP_ENGINE_CLI_ARGS_HPP
#define ULSP_ENGINE_CLI_ARGS_HPP

#include "engine/core/error.hpp"

#include <cstddef>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::cli {

/// A malformed flag value found after parsing (exit 2, like any usage error).
class UsageError final : public core::Error {
public:
    UsageError(std::string problem, std::string fix)
        : core::Error(core::ErrorCode::config, "ulsp command line", std::move(problem),
                      std::move(fix)) {}
};

struct FlagSpec {
    std::string_view name; // "--json"
    bool takes_value = false;
    std::string_view help;
};

struct VerbSpec {
    std::string_view name;
    std::string_view operands; // usage text for the positionals: "[path]"
    std::string_view summary;
    std::vector<FlagSpec> flags;
    std::size_t min_positional = 0;
    std::size_t max_positional = std::numeric_limits<std::size_t>::max();
};

struct Parsed {
    const VerbSpec* verb = nullptr;
    std::vector<std::string> positional;
    std::map<std::string, std::string, std::less<>> flags;

    bool has(std::string_view flag) const { return flags.contains(flag); }

    std::optional<std::string> value(std::string_view flag) const;

    /// A flag's value as a positive integer, `fallback` when absent; a
    /// malformed value is a UsageError.
    std::size_t number(std::string_view flag, std::size_t fallback) const;
};

/// `args` starts at the verb. `--flag=value` and `--flag value` both work;
/// `--` ends flags. Bad usage is a ConfigError naming the argument.
core::Result<Parsed> parse_args(std::span<const std::string_view> args,
                                std::span<const VerbSpec> verbs);

/// The usage text for every verb.
std::string usage_text(std::span<const VerbSpec> verbs);

} // namespace ulsp::cli

#endif // ULSP_ENGINE_CLI_ARGS_HPP
