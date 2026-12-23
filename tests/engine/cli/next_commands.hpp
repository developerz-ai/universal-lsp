// `next[]` of a `--json` answer is what a script runs as it is: a command, with every
// value in it. `expect_runnable` holds that: a program ulsp suggests, no placeholder,
// and each `ulsp ...` in it a command line that parses.
#ifndef ULSP_TESTS_ENGINE_CLI_NEXT_COMMANDS_HPP
#define ULSP_TESTS_ENGINE_CLI_NEXT_COMMANDS_HPP

#include "engine/cli/command.hpp"

#include <gtest/gtest.h>

#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {

/// The commands of a shell line, `|` and `&&` between them, each as its words. An
/// unquoted < or >, which is what a placeholder is to a shell, fails the test.
inline std::vector<std::vector<std::string>> shell_commands(std::string_view line) {
    std::vector<std::vector<std::string>> commands(1);
    std::string word;
    bool in_word = false;
    bool quoted = false;
    const auto end_word = [&] {
        if (in_word) {
            commands.back().push_back(word);
        }
        word.clear();
        in_word = false;
    };
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '\'') {
            quoted = !quoted;
            in_word = true;
        } else if (quoted) {
            word += c;
        } else if (c == ' ') {
            end_word();
        } else if (c == '|' || c == '&') {
            end_word();
            if (!commands.back().empty()) {
                commands.emplace_back();
            }
        } else {
            EXPECT_TRUE(c != '<' && c != '>') << "a placeholder in: " << line;
            if (c == '\\' && i + 1 < line.size()) {
                ++i;
            }
            word += line[i];
            in_word = true;
        }
    }
    EXPECT_FALSE(quoted) << "an open quote in: " << line;
    end_word();
    return commands;
}

inline void expect_runnable(const std::string& line) {
    static const std::set<std::string> programs{"brew",  "git",       "launchctl", "npm",
                                                "scoop", "systemctl", "ulsp",      "winget"};
    for (const auto& words : shell_commands(line)) {
        ASSERT_FALSE(words.empty()) << line;
        EXPECT_TRUE(programs.contains(words.front())) << "no command: " << line;
        if (words.front() != "ulsp") {
            continue;
        }
        const std::vector<std::string_view> args(words.begin() + 1, words.end());
        EXPECT_NO_THROW(static_cast<void>(cli::parse(args))) << line;
    }
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_CLI_NEXT_COMMANDS_HPP
