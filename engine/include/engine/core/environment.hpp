// Every environment variable the engine reads, in one table: its type, its
// default and what it is for. docs/engine/config.md lists the same ones, and
// tests/engine/contract/ checks both against the reads in the code.
#ifndef ULSP_ENGINE_CORE_ENVIRONMENT_HPP
#define ULSP_ENGINE_CORE_ENVIRONMENT_HPP

#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::core {

struct EnvironmentVariable {
    std::string_view name;
    /// duration, size, count, switch (any non-empty value) or path.
    std::string_view type;
    /// What an unset one means.
    std::string_view fallback;
    std::string_view meaning;
};

/// Ours first (`ULSP_*`, a public contract), then the platform's that we follow.
std::span<const EnvironmentVariable> environment_variables();

/// A `ULSP_*` variable that is set and that nothing reads.
struct IgnoredVariable {
    std::string name;
    std::string fix;
    /// Its name until 1.0, not a misspelling.
    bool renamed = false;
};

/// The variables of `set` (name and value) that are called like ours and are not read: a
/// renamed one names its replacement and the value to give it, a misspelt one the
/// nearest name, any other all there are.
std::vector<IgnoredVariable>
ignored_variables(const std::vector<std::pair<std::string, std::string>>& set);

/// The same over this process's environment.
std::vector<IgnoredVariable> ignored_variables();

/// Throws ConfigError for a renamed variable that is still set. Whatever serves calls
/// it first: a setting that stopped working must not go unnoticed.
void refuse_renamed_variables();

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_ENVIRONMENT_HPP
