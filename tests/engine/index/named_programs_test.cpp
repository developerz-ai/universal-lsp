// Which files are programs that somebody starts by their name, and what starts them
// (engine/src/index/named_programs.hpp).
#include "index/named_programs.hpp"
#include "index/test_files.hpp"
#include "name_uses_fixture.hpp"

#include <array>
#include <cstdint>
#include <set>
#include <string>

namespace ulsp::test {
namespace {

using Places = std::set<std::string>;

class NamedPrograms : public NameUses {
protected:
    std::uint32_t file(const std::string& path) const {
        const auto at = snap_->file_index(path);
        EXPECT_TRUE(at.has_value()) << path;
        return at.value_or(0);
    }

    bool is_program(const std::string& path) const {
        const auto root = repo();
        const indexer::TestFiles tests(*snap_);
        return indexer::NamedPrograms(*snap_, root, tests).has(file(path));
    }

    /// "path:byte" of each place that may start the program at `path`.
    Places started_from(const std::string& path) const {
        const auto root = repo();
        const indexer::TestFiles tests(*snap_);
        const auto starts =
            indexer::NamedPrograms(*snap_, root, tests).starts_of(std::array{file(path)}, nullptr);
        EXPECT_FALSE(starts.front().open);
        Places out;
        for (const auto& place : starts.front().places) {
            out.insert(snap_->files()[place.file]->path + ":" + std::to_string(place.begin));
        }
        return out;
    }
};

TEST_F(NamedPrograms, TheMarkOfOneIsAWordOfItsOwnAnywhere) {
    load({{"tools/show.py", "no__main__ = 1\n\nif __name__ == \"__main__\":\n    print(1)\n"},
          {"tools/part.py", "no__main__ = 1\n"}});
    EXPECT_TRUE(is_program("tools/show.py")) << "a longer name has it before";
    EXPECT_FALSE(is_program("tools/part.py"));
}

// Each is found by its directory, and so are the tests beside it.
TEST_F(NamedPrograms, ATestStartsTheProgramOfItsDirectory) {
    const std::string test = "package main\n\nfunc TestRun(t *testing.T) {}\n";
    load({{"cmd/show/main.go", "package main\n\nfunc main() {}\n"},
          {"cmd/show/run_test.go", test},
          {"cmd/show/more/run_test.go", test},
          {"cmd/list/main.go", "package main\n\nfunc main() {}\n"},
          {"cmd/list/run_test.go", test},
          {"cmd/list/part.go", "package main\n"}});
    EXPECT_EQ(started_from("cmd/show/main.go"), Places{"cmd/show/run_test.go:0"});
    EXPECT_EQ(started_from("cmd/list/main.go"), Places{"cmd/list/run_test.go:0"});
}

// A word that is everywhere is looked at only where it can be a file's: beside a quote, a slash or
// a dot, and in a string of its line, whatever stands on the lines before.
TEST_F(NamedPrograms, ACommonWordIsAFilesNameInAStringOfItsLine) {
    std::string text = "const it = \"a ' b\";\n";
    for (int i = 0; i < 250; ++i) {
        text += "run(config );\n";
    }
    const auto in_string = text.size() + std::string("sh(\"python ").size();
    text += "sh(\"python config now\"); run(config );\n`\nrun(config );\n";
    load({{"tools/config.py", "#!/usr/bin/env python\n"}, {"web/app.js", text}});
    EXPECT_EQ(started_from("tools/config.py"), Places{"web/app.js:" + std::to_string(in_string)});
}

} // namespace
} // namespace ulsp::test
