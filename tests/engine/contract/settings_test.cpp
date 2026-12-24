// docs/engine/config.md lists every setting there is: the environment variables and the
// keys of ulsp.toml, each with its type and default. Held here against the code, both
// ways, so that a setting is documented or it is not one.
#include "engine/core/environment.hpp"
#include "engine/core/error.hpp"
#include "engine/core/stdio.hpp"
#include "engine/core/units.hpp"
#include "engine/session/serve_settings.hpp"
#include "engine/workspace/config.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <map>
#include <set>
#include <sstream>

namespace ulsp::test {
namespace {

namespace fs = std::filesystem;
using Cells = std::vector<std::string>;

std::string slurp(const fs::path& file) {
    const auto text = core::read_file(file);
    EXPECT_TRUE(text.has_value()) << file;
    return text.value_or("");
}

/// The table rows under `heading` of config.md by their first cell, its backticks gone.
std::map<std::string, Cells> table(std::string_view heading) {
    std::map<std::string, Cells> out;
    std::istringstream in(slurp(ULSP_CONFIG_DOC));
    bool here = false;
    for (std::string line; std::getline(in, line);) {
        if (line.starts_with("#") && !line.starts_with("# ")) {
            here = line == heading;
        }
        if (!here || !line.starts_with("| `")) {
            continue;
        }
        Cells cells;
        std::istringstream row(line.substr(1));
        for (std::string cell; std::getline(row, cell, '|');) {
            const auto first = cell.find_first_not_of(' ');
            const auto last = cell.find_last_not_of(" \r");
            cells.push_back(first == std::string::npos ? "" : cell.substr(first, last - first + 1));
        }
        std::string name = cells.front();
        std::erase(name, '`');
        cells.erase(cells.begin());
        out.emplace(name, std::move(cells));
    }
    EXPECT_FALSE(out.empty()) << "no table under " << heading;
    return out;
}

TEST(EngineContractSettings, EveryVariableHasItsRowAndEveryRowItsVariable) {
    const auto rows = table("## Environment");
    for (const auto& v : core::environment_variables()) {
        const auto row = rows.find(std::string(v.name));
        const std::string line = "| `" + std::string(v.name) + "` | " + std::string(v.type) +
                                 " | " + std::string(v.fallback.empty() ? "-" : v.fallback) +
                                 " | " + std::string(v.meaning) + " |";
        ASSERT_NE(row, rows.end()) << "add the row\n" << line;
        const Cells expected{std::string(v.type),
                             std::string(v.fallback.empty() ? "-" : v.fallback),
                             std::string(v.meaning)};
        EXPECT_EQ(row->second, expected) << "the row is\n" << line;
    }
    EXPECT_EQ(rows.size(), core::environment_variables().size()) << "a row nothing reads";
}

/// The variables `text` reads: the "NAME" that is the first argument of each reader.
std::vector<std::string> variables_read(std::string_view text) {
    std::vector<std::string> out;
    for (const std::string_view reader : {"getenv(", "env_path(", "get(", "duration("}) {
        for (auto at = text.find(reader); at != std::string_view::npos;
             at = text.find(reader, at + 1)) {
            const auto quote = text.find_first_not_of(" \n", at + reader.size());
            if (quote == std::string_view::npos || text[quote] != '"') {
                continue;
            }
            const auto end = text.find('"', quote + 1);
            const auto name = text.substr(quote + 1, end - quote - 1);
            if (!name.empty() &&
                name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ_") == std::string_view::npos) {
                out.emplace_back(name);
            }
        }
    }
    return out;
}

// A variable read past the table would be one nobody can find.
TEST(EngineContractSettings, TheSourceReadsNoVariableTheTableLacks) {
    std::set<std::string> known;
    for (const auto& v : core::environment_variables()) {
        known.emplace(v.name);
    }
    known.insert({"LISTEN_PID", "NOTIFY_SOCKET"}); // named in the row of LISTEN_FDS
    std::set<std::string> found;
    for (const char* dir : {"engine/src", "analysis/src", "daemon", "cli"}) {
        for (const auto& entry :
             fs::recursive_directory_iterator(fs::path(ULSP_SOURCE_DIR) / dir)) {
            if (entry.path().extension() != ".cpp" && entry.path().extension() != ".hpp") {
                continue;
            }
            for (const auto& name : variables_read(slurp(entry.path()))) {
                found.insert(name);
                EXPECT_TRUE(known.contains(name)) << entry.path() << " reads " << name
                                                  << ": add it to engine/src/core/environment.cpp";
            }
        }
    }
    EXPECT_GT(found.size(), 12U) << "the scan reads no source";
}

// The documented default is the one an unset variable really has.
TEST(EngineContractSettings, TheDocumentedDefaultsAreTheRealOnes) {
    const auto unset = session::serve_settings([](const char*) -> const char* { return nullptr; });
    const std::map<std::string, std::chrono::milliseconds> real{
        {"ULSP_CACHE_TTL", unset.cache_ttl},
        {"ULSP_DAEMON_IDLE_EXIT", unset.idle_exit},
        {"ULSP_WORKSPACE_GRACE", unset.grace},
        {"ULSP_WORKSPACE_IDLE", unset.idle},
    };
    std::size_t durations = 0;
    for (const auto& v : core::environment_variables()) {
        if (v.type == "duration") {
            ++durations;
            const auto it = real.find(std::string(v.name));
            ASSERT_NE(it, real.end()) << v.name;
            EXPECT_EQ(core::duration_text(it->second), v.fallback) << v.name;
        }
    }
    EXPECT_EQ(durations, real.size());
}

// Every time takes its unit, and the refusal of a bare number says what to write.
TEST(EngineContractSettings, EveryDurationRefusesABareNumber) {
    for (const auto& v : core::environment_variables()) {
        if (v.type != "duration") {
            continue;
        }
        const auto with = [&](const char* value) {
            return session::serve_settings(
                [&](const char* name) -> const char* { return v.name == name ? value : nullptr; });
        };
        EXPECT_NO_THROW(static_cast<void>(with("90s"))) << v.name;
        try {
            static_cast<void>(with("600000"));
            ADD_FAILURE() << v.name << " took a number without a unit";
        } catch (const core::ConfigError& e) {
            EXPECT_NE(e.problem().find(v.name), std::string::npos) << e.problem();
            EXPECT_NE(e.fix().find("600000ms"), std::string::npos) << e.fix();
        }
    }
}

// A value nobody can read stops `ulsp serve` before a daemon starts, where somebody sees
// it: read later, by the daemon, it ends the session without a word.
TEST(EngineContractSettings, NoVariableWithATypeTakesNonsense) {
    std::size_t typed = 0;
    for (const auto& v : core::environment_variables()) {
        if (!v.name.starts_with("ULSP_") || v.type == "switch") {
            continue;
        }
        ++typed;
        try {
            static_cast<void>(session::serve_settings([&](const char* name) -> const char* {
                return v.name == name ? "nonsense" : nullptr;
            }));
            ADD_FAILURE() << v.name << " took nonsense: check it in session::serve_settings";
        } catch (const core::ConfigError& e) {
            EXPECT_NE(e.problem().find(v.name), std::string::npos) << e.problem();
        }
    }
    EXPECT_GE(typed, 6U);
}

std::string error_of(const std::string& toml) {
    try {
        static_cast<void>(workspace::Config::parse(toml, "ulsp.toml", ""));
    } catch (const core::ConfigError& e) {
        return e.what();
    }
    ADD_FAILURE() << "accepted " << toml;
    return {};
}

TEST(EngineContractSettings, EveryKeyOfUlspTomlHasItsRow) {
    const auto rows = table("### Keys");
    const workspace::Config defaults = workspace::Config::parse("", "ulsp.toml", "");
    EXPECT_EQ(rows.at("watch.quiet").at(1),
              "`" + core::duration_text(defaults.debounce().quiet) + "`");
    EXPECT_EQ(rows.at("watch.max_wait").at(1),
              "`" + core::duration_text(defaults.debounce().max_wait) + "`");
    // The parser's own answer to an unknown key is the list.
    for (const std::string table_name : {"index", "watch", "layers.x"}) {
        const std::string header = "[" + table_name + "]\nno_such_key = 1\n";
        const std::string error = error_of(header);
        const auto at = error.find("known keys in ");
        ASSERT_NE(at, std::string::npos) << error;
        std::string list = error.substr(error.find(": ", at) + 2);
        list = list.substr(0, list.find_first_of(";)("));
        std::set<std::string> known;
        std::istringstream words(list);
        for (std::string word; words >> word;) {
            std::erase(word, ',');
            known.insert(word);
        }
        const std::string prefix =
            (table_name == "layers.x" ? std::string("layers.<name>") : table_name) + ".";
        std::set<std::string> documented;
        for (const auto& [name, cells] : rows) {
            if (name.starts_with(prefix)) {
                documented.insert(name.substr(prefix.size()));
            }
        }
        EXPECT_EQ(documented, known) << "[" << table_name << "]";
    }
}

} // namespace
} // namespace ulsp::test
