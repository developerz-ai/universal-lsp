// Small programs of which a part is typed and not saved, and a rename that breaks each of them
// where it leaves a place behind without a word. What the rename does is one of two: it writes
// every place that goes with the name, or it refuses and says where one is.
#ifndef ULSP_TESTS_ENGINE_LSP_PROGRAM_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_LSP_PROGRAM_FIXTURE_HPP

#include "lsp_navigation_fixture.hpp"

#include <algorithm>
#include <map>
#include <ostream>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {

struct UnsavedProgram {
    std::string name;
    std::map<std::string, std::string> saved; // by path
    /// What the editor shows and nobody saved, of those and of files that are not there.
    std::map<std::string, std::string> typed;
    /// Where the rename starts: a file, and `|` before the name in a piece of its text.
    std::pair<std::string, std::string> from;
    /// `path:line`, 1-based: what goes with the name.
    std::vector<std::string> told;
    /// Nothing else may, and a rename that asks about it would ask for nothing.
    bool free = false;
};

inline void PrintTo(const UnsavedProgram& program, std::ostream* out) {
    *out << program.name;
}

class LspUnsavedPrograms : public LspNavigation,
                           public testing::WithParamInterface<UnsavedProgram> {
protected:
    void SetUp() override {
        for (const auto& [path, text] : GetParam().saved) {
            spit(repo() / path, text);
        }
        LspNavigation::SetUp();
        for (const auto& [path, text] : GetParam().typed) {
            open(uri(path), text);
        }
        const auto& path = GetParam().from.first;
        if (!GetParam().typed.contains(path)) {
            open(uri(path), GetParam().saved.at(path));
        }
    }

    /// The position of `from` in the text that the editor shows.
    std::string cursor() const {
        const auto& [path, marked] = GetParam().from;
        const auto shown = GetParam().typed.find(path);
        const std::string& text =
            shown != GetParam().typed.end() ? shown->second : GetParam().saved.at(path);
        const auto mark = marked.find('|');
        const auto whole = marked.substr(0, mark) + marked.substr(mark + 1);
        const auto found = text.find(whole);
        EXPECT_NE(found, std::string::npos) << path << " has no " << whole;
        const auto before = text.substr(0, found + mark);
        const auto line = std::ranges::count(before, '\n');
        const auto begin = before.rfind('\n') + 1; // npos + 1 is 0
        return this->at(uri(path), static_cast<std::uint32_t>(line),
                        static_cast<std::uint32_t>(before.size() - begin));
    }

    void writes_or_names_each_place() {
        const auto& told = GetParam().told;
        auto params = cursor();
        params.pop_back();
        const auto reply = request("textDocument/rename", params + R"(,"newName":"fresh"})");
        if (reply.error() != 0) {
            EXPECT_FALSE(GetParam().free) << reply.message();
            EXPECT_TRUE(std::ranges::any_of(told, [&](const std::string& place) {
                return reply.message().find(place) != std::string::npos;
            })) << reply.message();
            return;
        }
        std::set<std::string> edits;
        for (const auto& [file, line, column] : edited_places(reply)) {
            edits.insert(file + ":" + std::to_string(line + 1));
        }
        const std::set<std::string> wanted(told.begin(), told.end());
        EXPECT_TRUE(std::ranges::includes(edits, wanted)) << dump(reply);
        if (GetParam().free) {
            EXPECT_EQ(edits, wanted) << dump(reply);
        }
    }
};

inline std::string program_name(const testing::TestParamInfo<UnsavedProgram>& test) {
    return test.param.name;
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_LSP_PROGRAM_FIXTURE_HPP
