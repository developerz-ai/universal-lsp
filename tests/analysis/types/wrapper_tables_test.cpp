// The tables of library types (plugins/*/plugin.lua `types.wrappers`), held to code that uses
// each type and each entry of each row: wrappers/<language>. Every use there is certain, and a
// row, a type or an entry that no code uses fails, for nothing would say that it is true.
#include "../project.hpp"
#include "analysis/extract/type_hints.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

class WrapperTables : public ::testing::TestWithParam<std::string> {
protected:
    std::map<std::string, std::string> files() const {
        return test::read_tree(std::filesystem::path(ULSP_WRAPPER_TABLES) / GetParam());
    }
};

bool word_byte(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

/// `text` has `word`, whole.
bool has_word(std::string_view text, std::string_view word) {
    for (auto at = text.find(word); at != std::string_view::npos; at = text.find(word, at + 1)) {
        const auto end = at + word.size();
        if ((at == 0 || !word_byte(text[at - 1]) || !word_byte(word.front())) &&
            (end == text.size() || !word_byte(text[end]) || !word_byte(word.back()))) {
            return true;
        }
    }
    return false;
}

/// `code` takes a value by `entry`, as the table spells it.
bool uses(std::string_view code, std::string entry) {
    if (entry == "for") {
        return has_word(code, "for") || has_word(code, "foreach");
    }
    if (entry == "[]") {
        return code.find("x[") != std::string_view::npos;
    }
    if (entry == ".1") {
        return code.find("(_, r)") != std::string_view::npos;
    }
    if (entry == "?" || entry == "await") {
        return has_word(code, entry);
    }
    if (entry.ends_with("()")) {
        entry.resize(entry.size() - 2);
        return has_word(code, "." + entry);
    }
    return has_word(code, "." + entry) || has_word(code, "::" + entry) ||
           code.find(entry + "(") != std::string_view::npos;
}

TEST_P(WrapperTables, EveryUseIsCertain) {
    const auto all = files();
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, all);
    std::map<std::string, std::set<std::string>> found; // by caller, what its `grade` leads to
    std::istringstream lines(test::reference_edges(g));
    for (std::string line; std::getline(lines, line);) {
        const auto end = line.find(" -");
        const auto target = line.substr(line.rfind(' ') + 1);
        if (target.ends_with("grade") || target.ends_with("Grade")) {
            found[line.substr(0, end)].insert(line.substr(end + 1));
        }
    }
    std::size_t callers = 0;
    for (const auto& [path, text] : all) {
        const auto* language = test::detect(path, text);
        if (resolve::Resolver::is_config(path) || language == nullptr) {
            continue;
        }
        const auto facts = test::extract(language->id(), text);
        for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
            const auto name = facts.str(facts.refs.name[r]);
            const auto in = facts.refs.enclosing[r];
            if ((name != "grade" && name != "Grade") || in == extract::kNone) {
                continue;
            }
            ++callers;
            const auto caller = path + ":" + std::string(facts.str(facts.defs.qualified_name[in]));
            const auto bytes = facts.defs.range[in].bytes;
            const auto code = text.substr(bytes.begin, bytes.end - bytes.begin);
            const std::string type = code.find("Small") == std::string::npos ? "Row" : "Small";
            const auto& leads = found[caller];
            // Of the target the class, which its file is called after: `Row.cs:Row.Grade`.
            const auto of_type = [&](const std::string& lead) {
                return lead.find(":" + type + ".") != std::string::npos ||
                       lead.find(":" + type + "::") != std::string::npos;
            };
            EXPECT_TRUE(leads.size() == 1 && leads.begin()->starts_with("-calls[resolved]-> ") &&
                        of_type(*leads.begin()))
                << caller << " " << ::testing::PrintToString(leads) << "\n"
                << code;
        }
    }
    EXPECT_GT(callers, 20U);
}

TEST_P(WrapperTables, EveryEntryIsUsed) {
    // The code of a row stands behind `row: <its first type>`.
    std::map<std::string, std::string, std::less<>> code;
    for (const auto& [path, text] : files()) {
        constexpr std::string_view kRow = "row: ";
        for (auto at = text.find(kRow); at != std::string::npos;) {
            const auto next = text.find(kRow, at + 1);
            const auto section = text.substr(at + kRow.size(), next - at - kRow.size());
            code[section.substr(0, section.find('\n'))] += section;
            at = next;
        }
    }
    const auto* index = types::builtin_rule_index(GetParam());
    ASSERT_NE(index, nullptr);
    EXPECT_FALSE(index->rules().wrappers.empty());
    for (const auto& row : index->rules().wrappers) {
        const auto& first = row.types.front();
        const auto section = code.find(first);
        if (section == code.end()) {
            ADD_FAILURE() << "no code uses the row of " << first
                          << ": write some behind `row: " << first << "`, or drop the row";
            continue;
        }
        for (const auto& type : row.types) {
            EXPECT_TRUE(type == "[]" || has_word(section->second, type)) << first << ": " << type;
        }
        auto entries = row.gives;
        entries.insert(entries.end(), row.keeps.begin(), row.keeps.end());
        for (const auto& passes : row.passes) { // `map_or:2`: at which place is not looked at
            entries.emplace_back(extract::passed_to(passes).method);
        }
        entries.insert(entries.end(), row.wraps.begin(), row.wraps.end());
        for (const auto& makes : row.makes) {
            entries.insert(entries.end(), makes.by.begin(), makes.by.end());
        }
        const bool indexes = std::ranges::any_of(
            index->rules().nodes, [](const auto& node) { return node.role == types::Role::index; });
        for (const auto& entry : entries) {
            // `array_type` alone says `[]`, in a language that may read no such node (Swift).
            EXPECT_TRUE(uses(section->second, entry) || (entry == "[]" && !indexes))
                << first << ": " << entry;
        }
    }
}

TEST(WrapperIdentity, CSharpLibraryRulesRequireTheExpectedArity) {
    const auto* index = types::builtin_rule_index("csharp");
    ASSERT_NE(index, nullptr);
    const auto& rules = index->rules();
    ASSERT_NE(rules.wrapper("Dictionary"), nullptr);
    ASSERT_NE(rules.wrapper("List"), nullptr);
    EXPECT_EQ(rules.wrapper("Dictionary`2"), rules.wrapper("Dictionary"));
    EXPECT_EQ(rules.wrapper("List`1"), rules.wrapper("List"));
    for (const auto name : {"Dictionary`0", "Dictionary`1", "Dictionary`3", "Dictionary`", "List`2",
                            "Shop.Dictionary`2"}) {
        EXPECT_EQ(rules.wrapper(name), nullptr) << name;
    }
}

TEST(WrapperIdentity, CSharpDictionaryUsesTheValueRatherThanTheKey) {
    const std::string reader = R"cs(
using System.Collections.Generic;

class Reader {
    void Read(Dictionary<Key, Row> rows, Key key) { rows[key].Grade(); }
}
)cs";
    const std::string rows = R"cs(
class Key { public int Grade() => 0; }
class Row { public int Grade() => 1; }
)cs";
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"Reader.cs", reader}, {"Rows.cs", rows}});
    std::vector<std::string> calls;
    for (const auto& edge : g.dump_edges()) {
        if (edge.starts_with("Reader.cs:Reader.Read -calls")) {
            calls.push_back(edge);
        }
    }
    const std::vector<std::string> expected{
        "Reader.cs:Reader.Read -calls[resolved]-> Rows.cs:Row.Grade"};
    EXPECT_EQ(calls, expected);
}

INSTANTIATE_TEST_SUITE_P(Languages, WrapperTables,
                         ::testing::Values("csharp", "java", "kotlin", "python", "rust", "swift"),
                         [](const auto& tested) { return tested.param; });

} // namespace
