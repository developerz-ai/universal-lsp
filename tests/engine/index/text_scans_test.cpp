// What is read back from a file's text beside its tree: the code before a place, and what is given
// to a name in a definition.
#include "analysis/extract/vocabulary.hpp"
#include "analysis/parse/language_registry.hpp"
#include "index/code_before.hpp"
#include "index/file_tables.hpp"
#include "index/syntax_text.hpp"
#include "index_fixture.hpp"

#include <cstdint>
#include <stop_token>
#include <string>
#include <string_view>

namespace ulsp::test {
namespace {

/// The receiver of the last `open` of `text`, as somebody with its tree reads it.
std::string receiver(std::string_view language, const std::string& text) {
    const auto& languages = analysis::parse::LanguageRegistry::builtin();
    const auto* its = languages.find(language);
    if (its == nullptr) {
        ADD_FAILURE() << language;
        return {};
    }
    const indexer::SyntaxText read(*its, languages, text, std::stop_token{});
    const auto at = text.rfind("open");
    const auto* tree = read.covering(static_cast<std::uint32_t>(at), std::stop_token{});
    if (tree == nullptr) {
        ADD_FAILURE() << "no tree of " << text;
        return {};
    }
    const indexer::CodeBefore before(text, its->rules().receivers, read, *tree);
    const auto accessor = before.accessor(at);
    return accessor.kind == indexer::Accessor::Kind::member
               ? std::string(before.receiver(accessor.begin))
               : "no member";
}

TEST(CodeBefore, ACommentOfLuaMayBeOfAnyLevel) {
    for (const std::string comment : {"--[[ a ]]", "--[=[ a ]=]", "--[==[ a ]=] ]==]"}) {
        EXPECT_EQ(receiver("lua", "till. " + comment + " open()\n"), "till") << comment;
    }
    EXPECT_EQ(receiver("lua", "tills[at[1]].open()\n"), "?");
}

TEST(CodeBefore, ABracketInAStringOpensNoCall) {
    for (const std::string path : {"./a", "./a(b", "./a)b", "./(a)"}) {
        EXPECT_EQ(receiver("javascript", "require('" + path + "').open();\n"), "require") << path;
    }
    EXPECT_EQ(receiver("javascript", "make('(').open();\n"), "?");
}

// A blank stands before a path from the root, and may stand in any other.
TEST(CodeBefore, APathWithBlanksInItIsOne) {
    EXPECT_EQ(receiver("cpp", "int f() { return ns :: till.open(); }\n"), "ns :: till");
    EXPECT_EQ(receiver("cpp", "int f() { return ns ::desk::till.open(); }\n"), "ns ::desk::till");
    EXPECT_EQ(receiver("cpp", "int f() { return ::ns::till.open(); }\n"), "ns::till");
    EXPECT_EQ(receiver("ruby", "puts ::Shop::Till.open\n"), "Shop::Till");
}

class GivenIn : public IndexFixture {};

TEST_F(GivenIn, IsTheWholeNameOnBothSides) {
    const std::string text = "def a(self, itself):\n    itself.run = 1\n    self.runs = 2\n\n\n"
                             "def b(self):\n    self.run = 1\n\n\n"
                             "def c(self):\n    self.run: int\n\n\n"
                             "def d(self):\n    return self.run == 1\n";
    spit(repo() / "given.py", text);
    const auto index = open();
    const auto snap = index->settle().snapshot;
    const auto file = snap->file_index("given.py");
    ASSERT_TRUE(file);
    const auto& facts = snap->files()[*file]->extracted->facts();
    ASSERT_GE(facts.defs.size(), 4U);
    indexer::FileTables tables(facts, text);
    for (std::uint32_t def = 0; def < facts.defs.size(); ++def) {
        if (!analysis::extract::callable(facts.defs.kind[def])) {
            continue; // a field, whose text is the line that gives it something
        }
        const auto name = facts.str(facts.defs.name[def]);
        EXPECT_EQ(tables.given_in(def, "self.run"), name == "b" || name == "c") << name;
    }
}

} // namespace
} // namespace ulsp::test
