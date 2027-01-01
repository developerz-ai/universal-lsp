// A rename of a name that is used in thousands of files asks of each place whether the new one may
// stand there. An ordinary name may, wherever one stood, and for that no file is parsed.
#include "analysis/parse/language_registry.hpp"
#include "index/mutation_safety.hpp"
#include "index/name_reasons.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <ostream>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {
namespace {

const analysis::parse::Language& language(std::string_view id) {
    return *analysis::parse::LanguageRegistry::builtin().find(id);
}

/// What rename_targets() says where nothing can be parsed any more: nothing at all where it need
/// not.
std::optional<indexer::MutationBlocker> unparsed(std::string_view id, std::string_view text,
                                                 std::string_view old, std::string now) {
    std::stop_source stopped;
    stopped.request_stop();
    const auto begin = static_cast<std::uint32_t>(text.find(old));
    std::vector<edit::TextEdit> edits{
        {begin, begin + static_cast<std::uint32_t>(old.size()), std::move(now)}};
    return indexer::rename_targets(language(id), "src/till.x", text, edits, 2021,
                                   stopped.get_token());
}

struct Place {
    const char* language;
    const char* text;
    const char* old;
    const char* now;
};

void PrintTo(const Place& c, std::ostream* out) {
    *out << c.language << ": " << c.old << " -> " << c.now;
}

TEST(RenameTargets, AnOrdinaryNameNeedsNoParse) {
    for (const Place& c : std::vector<Place>{
             {"typescript", "export function load() {}\n", "load", "fetchAll"},
             {"tsx", "const Till = () => <b />;\n", "Till", "Desk"},
             {"java", "class Till { void load() {} }\n", "load", "fetchAll"},
             {"rust", "fn load() {}\n", "load", "fetch_all"},
             {"csharp", "class Till { void @class() {} }\n", "@class", "Fetch"},
         }) {
        const auto said = unparsed(c.language, c.text, c.old, c.now);
        EXPECT_FALSE(said) << ::testing::PrintToString(c) << ": " << said->message();
    }
}

TEST(RenameTargets, WhatMayBeMoreThanANameIsParsed) {
    for (const Place& c : std::vector<Place>{
             {"typescript", "export function load() {}\n", "load", "await"},
             {"typescript", "export function load() {}\n", "load", "satisfies"},
             {"typescript", "export class Load {}\n", "Load", "unknown"},
             {"typescript", "const a = { load };\n", "load", "load: fetchAll"},
             {"java", "class Till { void load() {} }\n", "load", "yield"},
             {"java", "class Till { void load() {} }\n", "load", "record"},
             {"rust", "fn load() {}\n", "load", "gen"},
             {"rust", "fn load() {}\n", "load", "r#type"},
             {"csharp", "class Till { void Load() {} }\n", "Load", "from"},
             {"csharp", "class Till { void Load() {} }\n", "Load", "@class"},
             // Which letters beyond ASCII a name may have the grammar says.
             {"csharp", "class Till { void Load() {} }\n", "Load", "Öffnen"},
             {"rust", "fn load() {}\n", "load", "💡"},
             // No whole name is replaced: it would be one with what is beside it.
             {"rust", "fn load_all() {}\n", "load", "fetch"},
         }) {
        const auto said = unparsed(c.language, c.text, c.old, c.now);
        ASSERT_TRUE(said) << ::testing::PrintToString(c);
        EXPECT_NE(said->message().find("could not be checked"), std::string::npos)
            << said->message();
    }
}

} // namespace
} // namespace ulsp::test
