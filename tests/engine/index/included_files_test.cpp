// `#include "commands.def"`: a file that no plugin claims is read in the language of the file
// it is included from, whenever either of the two comes or changes.
#include "../workspace/fake_watcher.hpp"
#include "index_fixture.hpp"

#include <utility>

namespace ulsp::test {
namespace {

class IncludedFiles : public IndexFixture {
protected:
    /// One that hears of what changes from `kernel_`.
    std::unique_ptr<indexer::WorkspaceIndex> watching() {
        auto o = options();
        o.watcher = [this](const fs::path&) { return fake_watcher(kernel_); };
        return open(std::move(o));
    }

    void write(const std::string& path, const std::string& text) {
        spit(repo() / path, text);
        kernel_.path(path);
    }

    /// The language the file is indexed in; "" for none.
    static std::string language(const indexer::IndexSnapshot& snap, const std::string& path) {
        const auto at = snap.file_index(path);
        return at ? std::string(snap.files()[*at]->language()) : std::string{};
    }

    static std::vector<std::string> names(const indexer::IndexSnapshot& snap,
                                          const std::string& path) {
        std::vector<std::string> out;
        if (const auto at = snap.file_index(path)) {
            const auto& facts = snap.files()[*at]->extracted->facts();
            for (const auto name : facts.defs.name) {
                out.emplace_back(facts.str(name));
            }
        }
        return out;
    }

    FakeKernel kernel_;
};

using Names = std::vector<std::string>;

TEST_F(IncludedFiles, AreReadInTheLanguageOfTheFileThatIncludesThem) {
    spit(repo() / "db/commands.c", "struct cmd table[] = {\n#include \"commands.def\"\n};\n");
    spit(repo() / "db/commands.def", "{\"geodist\", geodistCommand},\n");
    spit(repo() / "ui/node.cpp", "#include \"./node.compat.inc\"\n#include <vector>\n");
    spit(repo() / "ui/node.compat.inc",
         "void Node::rename(int n) {\n}\n#include \"node.more.inc\"\n");
    spit(repo() / "ui/node.more.inc", "void Node::again() {}\n");
    spit(repo() / "ir/lib/ops.cpp", "#include \"ir/ops.def\"\n");
    spit(repo() / "ir/include/ir/ops.def", "int op_count;\n");
    spit(repo() / "win/exports.def", "EXPORTS\n    geodistCommand\n");
    spit(repo() / "web/page.inc", "<?php function page() {}\n");
    spit(repo() / "web/page.py", "import page.inc\n");
    auto index = open();
    const auto snap = index->settle().snapshot;
    EXPECT_EQ(language(*snap, "db/commands.def"), "c");
    EXPECT_EQ(language(*snap, "ui/node.compat.inc"), "cpp");
    EXPECT_EQ(names(*snap, "ui/node.compat.inc"), Names{"rename"});
    EXPECT_EQ(names(*snap, "ui/node.more.inc"), Names{"again"});
    EXPECT_EQ(names(*snap, "ir/include/ir/ops.def"), Names{"op_count"});
    EXPECT_EQ(language(*snap, "win/exports.def"), "") << "nobody includes it";
    EXPECT_EQ(language(*snap, "web/page.inc"), "");
}

TEST_F(IncludedFiles, AFileThatComesAfterItsIncluderIsRead) {
    spit(repo() / "db/commands.c", "#include \"commands.def\"\n");
    auto index = watching();
    EXPECT_EQ(language(*index->settle().snapshot, "db/commands.def"), "");
    write("db/commands.def", "int first;\n");
    EXPECT_EQ(names(*index->settle().snapshot, "db/commands.def"), Names{"first"});
    // And one there was before the line that includes it.
    write("db/later.def", "int later;\n");
    EXPECT_EQ(language(*index->settle().snapshot, "db/later.def"), "");
    write("db/commands.c", "#include \"commands.def\"\n#include \"later.def\"\n");
    EXPECT_EQ(names(*index->settle().snapshot, "db/later.def"), Names{"later"});
}

TEST_F(IncludedFiles, AnEditAfterARestartIsReadInTheSameLanguage) {
    spit(repo() / "db/commands.c", "#include \"commands.def\"\n");
    spit(repo() / "db/commands.def", "int first;\n");
    {
        auto index = open();
        ASSERT_EQ(names(*index->settle().snapshot, "db/commands.def"), Names{"first"});
        ASSERT_TRUE(index->checkpoint().has_value());
    }
    auto index = watching();
    index->load_answers();
    EXPECT_EQ(names(*index->snapshot(), "db/commands.def"), Names{"first"});
    write("db/commands.def", "int first;\nint second;\n");
    EXPECT_EQ(names(*index->settle().snapshot, "db/commands.def"), (Names{"first", "second"}));
    write("db/commands.def", "int second;\n");
    EXPECT_EQ(names(*index->settle().snapshot, "db/commands.def"), Names{"second"});
    fs::remove(repo() / "db/commands.def");
    kernel_.path("db/commands.def");
    EXPECT_EQ(language(*index->settle().snapshot, "db/commands.def"), "");
}

} // namespace
} // namespace ulsp::test
