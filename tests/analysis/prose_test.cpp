// Where a file has its comments and strings (extract/prose.hpp), as an index keeps it.
#include "analysis/extract/code_words.hpp"
#include "analysis/extract/prose.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "engine/core/error.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;
using extract::ProseKind;

std::string encoded(std::string_view language, std::string_view text) {
    const ulsp::core::ArenaScope scope;
    const auto& registry = parse::LanguageRegistry::builtin();
    std::string prose;
    const auto facts = extract::extract_file_facts(*registry.find(language), text,
                                                   {.registry = &registry,
                                                    .stop = {},
                                                    .scratch = scope.resource(),
                                                    .skip = {},
                                                    .prose = &prose});
    EXPECT_TRUE(facts.has_value());
    return prose;
}

/// The kind of the first place in `text` that has `word`.
std::optional<ProseKind> kind_of(std::string_view language, std::string_view text,
                                 std::string_view word) {
    const extract::ProseMap map(encoded(language, text));
    EXPECT_TRUE(map.known());
    const auto at = static_cast<std::uint32_t>(text.find(word));
    return map.at(at, at + static_cast<std::uint32_t>(word.size()));
}

TEST(Prose, IsOfTheKindItsGrammarSays) {
    constexpr std::string_view python = "# one two\nx = 'three' if y else f'four {z} five'\n";
    EXPECT_EQ(kind_of("python", python, "two"), ProseKind::comment);
    EXPECT_EQ(kind_of("python", python, "three"), ProseKind::string);
    EXPECT_EQ(kind_of("python", python, "four"), ProseKind::string);
    EXPECT_EQ(kind_of("python", python, "five"), ProseKind::string);
    EXPECT_EQ(kind_of("python", python, "z"), std::nullopt) << "code in a string";
    EXPECT_EQ(kind_of("python", python, "else"), std::nullopt);
    EXPECT_EQ(kind_of("javascript", "const x = /run/;\n", "run"), ProseKind::other);
    EXPECT_EQ(kind_of("php", "<b>page</b><?php code(); // said\n", "page"), ProseKind::page);
    EXPECT_EQ(kind_of("php", "<b>page</b><?php code(); // said\n", "code"), std::nullopt);
    EXPECT_EQ(kind_of("php", "<b>page</b><?php code(); // said\n", "said"), ProseKind::comment);
}

TEST(Prose, OfAListOrAnotherLanguageIsNotSaid) {
    EXPECT_EQ(kind_of("ruby", "%w[run stop]\n", "run"), std::nullopt);
    EXPECT_EQ(kind_of("ruby", "a = <<~JS\n  run() // said\nJS\n", "said"), std::nullopt);
    EXPECT_EQ(encoded("vue", "<template><b>page</b></template>\n"), "") << "a page is no program";
}

// Nothing stands between the lines of a comment, so they are one stretch: half of what a file of
// such lines would take.
TEST(Prose, TheLinesOfACommentTakeWhatOneTakes) {
    std::string text;
    for (int i = 0; i < 100; ++i) {
        text += "# said of it\n";
    }
    EXPECT_LE(encoded("python", text).size(), 6U);
    EXPECT_EQ(kind_of("python", text, "said"), ProseKind::comment);
    EXPECT_EQ(kind_of("python", "# one\nrun()\n# two\n", "run"), std::nullopt);
}

// C, C++ and Rust find it on the walk that their scopes and macro calls need.
TEST(Prose, OnTheWayOfAnotherWalkIsWhatOneOfItsOwnFinds) {
    for (const auto& [language, text] : std::initializer_list<std::pair<const char*, const char*>>{
             {"c", "/* one */\n#define TWO \"three\"\nint f(void) { return 'x'; } // four\n"},
             {"cpp", "// one\nnamespace a {\nclass B { /* two */ char c = 'c'; };\n}\n"
                     "auto s = R\"(three four)\" \"five\"; // six"},
             {"cpp", "int f( { \"one\nint g() { return \"two\"; } // three\n"},
             {"cpp", "// alone"},
             {"cpp", ""},
             {"rust", "//! one\nmod a {\n    fn f() { println!(\"two {f}\"); /* three */ }\n}\n"
                      "/// four\nstatic S: &str = r#\"five\"#; // six"},
             {"rust", "// alone"}}) {
        SCOPED_TRACE(std::string(language) + ": " + text);
        const ulsp::core::ArenaScope scope;
        std::string words;
        std::string prose;
        const auto facts = extract::extract_file_facts(test::language(language), text,
                                                       {.registry = nullptr,
                                                        .stop = {},
                                                        .scratch = scope.resource(),
                                                        .skip = {},
                                                        .words = &words,
                                                        .prose = &prose});
        ASSERT_TRUE(facts.has_value());

        const auto tree = parse::parse({.language = test::language(language).ts_language(),
                                        .bytes = text,
                                        .old_tree = nullptr,
                                        .included_ranges = {}},
                                       {});
        const auto root = ts_tree_root_node(tree.value().get());
        extract::ProseFinder own(root, text, false);
        extract::find_prose(own, root, nullptr);
        const auto found = own.take();
        EXPECT_EQ(words, extract::code_words(facts.value(), text, found, {}));
        EXPECT_EQ(prose, std::string_view(language) == "rust"
                             ? "" // an index has none of it
                             : extract::encode_prose(found, text, {}));
    }
}

TEST(Prose, NothingIsKnownWithoutBytesAndOthersAreRefused) {
    EXPECT_FALSE(extract::ProseMap().known());
    EXPECT_FALSE(extract::ProseMap("").known());
    EXPECT_TRUE(extract::ProseMap(encoded("python", "x = 1\n")).known());
    EXPECT_THROW(extract::ProseMap("\x02"), ulsp::core::InvariantError);
    EXPECT_THROW(extract::ProseMap("\x01\x05"), ulsp::core::InvariantError) << "half of one";
    EXPECT_THROW(extract::ProseMap(std::string_view("\x01\x05\x00", 3)), ulsp::core::InvariantError)
        << "a stretch of nothing";
}

} // namespace
