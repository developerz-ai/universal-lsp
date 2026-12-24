// The rows of the command table, in help's order, and the flags several share.
#ifndef ULSP_ENGINE_SRC_CLI_COMMAND_ROWS_HPP
#define ULSP_ENGINE_SRC_CLI_COMMAND_ROWS_HPP

#include "engine/cli/command.hpp"

#include <initializer_list>
#include <vector>

namespace ulsp::cli::rows {

inline Flag json_flag() {
    return {.name = "--json", .help = "print the {status, summary, data, next} envelope"};
}

/// `own`, then what every command that answers about one repository takes.
inline std::vector<Flag> in_workspace(std::initializer_list<Flag> own) {
    std::vector<Flag> flags(own);
    flags.push_back({.name = "--root",
                     .help = "the repository",
                     .type = Value::path,
                     .value = "<dir>",
                     .fallback = "the one this directory is in"});
    flags.push_back(json_flag());
    flags.push_back({.name = "--no-daemon",
                     .help = {},
                     .refused = "it never uses the daemon: drop --no-daemon"});
    return flags;
}

inline Operand workspace_operand() {
    return {.name = "path", .help = "the repository, as --root names it", .workspace = true};
}

inline Flag limit_flag(std::string_view fallback, std::string_view help) {
    return {.name = "--limit",
            .help = help,
            .type = Value::count,
            .value = "<n>",
            .fallback = fallback};
}

inline Flag heuristic_flag() {
    return {.name = "--allow-heuristic",
            .help = "also follow edges that are not proven (heuristic, candidate)"};
}

std::vector<Command> index_commands();    // commands_index.cpp
std::vector<Command> question_commands(); // commands_questions.cpp
std::vector<Command> check_commands();    // commands_checks.cpp
std::vector<Command> setup_commands();    // commands_setup.cpp

} // namespace ulsp::cli::rows

#endif // ULSP_ENGINE_SRC_CLI_COMMAND_ROWS_HPP
