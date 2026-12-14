// The level `status` reports for a language is the one the generated language
// table documents: one definition of depth (ADR 0005), two places to read it.
#include "engine/index/index_stats.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <map>
#include <string>

namespace {

using ulsp::analysis::parse::LanguageRegistry;

/// language id -> level, from the rows "| `id` | level | ...".
std::map<std::string, std::string> documented_levels() {
    std::ifstream in(ULSP_REPO_ROOT "/docs/plugins/languages.md");
    std::map<std::string, std::string> out;
    for (std::string line; std::getline(in, line);) {
        if (!line.starts_with("| `")) {
            continue;
        }
        const auto id_end = line.find('`', 3);
        const auto begin = line.find_first_not_of("| ", id_end + 1);
        const auto end = line.find(' ', begin);
        out[line.substr(3, id_end - 3)] = line.substr(begin, end - begin);
    }
    return out;
}

TEST(EngineLanguageLevel, StatusAgreesWithTheGeneratedTable) {
    std::map<std::string, std::string> reported;
    for (const auto& language : LanguageRegistry::builtin().languages()) {
        reported[std::string(language->id())] = ulsp::indexer::declared_level(*language);
    }
    EXPECT_EQ(reported, documented_levels());
}

TEST(EngineLanguageLevel, NoLanguageClaimsT4) {
    for (const auto& language : LanguageRegistry::builtin().languages()) {
        EXPECT_EQ(ulsp::indexer::declared_level(*language).find("T4"), std::string_view::npos)
            << language->id();
    }
}

} // namespace
